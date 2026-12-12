// Android 音频后端（T4.1）。
//
// 结构（受 task.md 的硬性约束驱动：音频回调中禁止分配内存、做 I/O、加锁、休眠）：
//
//   解码线程 ──写入──▶ 每通道无锁环形缓冲（SPSC） ──读取──▶ AAudio 回调 ──▶ 设备
//
// 解码用 xclannad 的 WAVFILE 系列（NWA / WAV / OGG），经 MakeConverter 统一转成
// 48kHz 立体声 16-bit —— 正好是 AAudio 的格式，回调里只做加权重采样无关的混音。
//
// 环形缓冲按通道预分配且永不释放，因此音频回调永远持有有效指针、也不需要锁；
// 通道的启停与音量用原子变量表达。

#ifndef RLVM_APP_SRC_MAIN_CPP_ANDROID_AUDIO_ENGINE_H_
#define RLVM_APP_SRC_MAIN_CPP_ANDROID_AUDIO_ENGINE_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

struct WAVFILE;

namespace rlvm_android {

constexpr int kAudioSampleRate = 48000;
constexpr int kAudioChannels = 2;
constexpr int kAudioMaxChannels = 32;
// 影片音频专用的混音通道（v0.2.3 / M4）：游戏自己用 0..31，多出来的这一路留给
// MOV 播放器，避免和 BGM/SE/语音的通道号抢。
constexpr int kMovieAudioChannel = kAudioMaxChannels;
// 游戏侧的两路"分组"通道号（与 android_system.cpp 的映射一致）：
//   · BGM  —— 对应上游用 Mix_HookMusic 维护的独立音乐流（android_system.cpp: kBgmEngineChannel）
//   · 语音 —— 上游 `KOE_CHANNEL = NUM_BASE_CHANNELS(16) + NUM_EXTRA_WAVPLAY_CHANNELS(8)`
// 分组增益/鸭子（见 SetAudioMix）就作用在这两路上，SE（0..23）与影片（32）不受影响。
constexpr int kEngineChannelKoe = 24;
constexpr int kEngineChannelBgm = 30;

/** 交错立体声 16-bit PCM 的帧数统计。 */
class FrameRing {
 public:
  explicit FrameRing(size_t capacity_frames);

  /** 生产者：写入若干帧，返回实际写入的帧数。 */
  size_t Write(const int16_t* src, size_t frames);
  /** 消费者（音频回调）：读取若干帧，返回实际读到的帧数。 */
  size_t Read(int16_t* dst, size_t frames);

  size_t Available() const;
  size_t Space() const;
  size_t capacity_frames() const { return capacity_; }
  void Reset();

 private:
  std::vector<int16_t> data_;
  size_t capacity_;
  std::atomic<size_t> head_{0};  // 读位置（帧）
  std::atomic<size_t> tail_{0};  // 写位置（帧）
  // 代次：每次 Reset 递增。读/写两端都用它检测"本次操作期间是否被 Reset 过"，
  // 因为 Reset 由控制线程发起、而读写分别在解码线程与音频回调上并发进行——
  // 没有这个计数，回调会在 Reset 后按旧位置读到缓冲里的陈旧数据（起播爆音）。
  std::atomic<uint32_t> generation_{0};
};

/** 可播放的音源：按需解码出交错立体声 16-bit 帧。 */
class AudioSource {
 public:
  virtual ~AudioSource() {}
  virtual size_t ReadFrames(int16_t* out, size_t frames) = 0;
  // ReadFrames 返回 0 时区分流式音源暂缺数据和永久 EOF。
  virtual bool WaitingForData() const { return false; }
  virtual bool Rewind() = 0;
};

/** 由 xclannad 的 WAVFILE 流驱动的音源。 */
class WavFileSource : public AudioSource {
 public:
  explicit WavFileSource(WAVFILE* file);
  ~WavFileSource() override;

  size_t ReadFrames(int16_t* out, size_t frames) override;
  bool Rewind() override;

 private:
  std::unique_ptr<WAVFILE> file_;
  bool first_read_logged_ = false;  // 起播噪点诊断：只打印一次头部样本
};

/**
 * 采样率转换装饰器：把 source_rate 的音源线性插值重采样到 target_rate。
 *
 * 为什么必须自己来：xclannad 的 `WAVFILE::MakeConverter` 调 `SDL_BuildAudioCVT` 时
 * **把源速率也传成了目标速率**（`freq`），于是 SDL 认为不需要转换；它自带的
 * `conv_wave_rate` 又只在「目标速率 < 源速率」时才生效。结果是低于 48kHz 的音源
 * 一律按 48kHz 播放：本作 BGM 是 44.1kHz，会**快约 8.8%**——听感就是音调整体偏高
 * （约 1.5 个半音），高频也因此顶上去了。
 *
 * 这里不改上游/vendored 代码，只在音源外面套一层：不分配、不加锁（只在解码线程用），
 * 与音频回调的「禁止分配/IO/加锁/休眠」约束无关。
 */
class ResamplingSource : public AudioSource {
 public:
  ResamplingSource(std::unique_ptr<AudioSource> inner,
                   int source_rate,
                   int target_rate);
  ~ResamplingSource() override = default;

  size_t ReadFrames(int16_t* out, size_t frames) override;
  bool Rewind() override;

  bool WaitingForData() const override {
    return inner_ && inner_->WaitingForData();
  }

  double ratio() const { return step_; }

 private:
  /** 补充输入缓冲；返回 false 表示输入已耗尽。 */
  bool Refill();

  // 输入块大小。取大一些可以摊薄每次 Refill 的搬运成本。
  static constexpr size_t kInputFrames = 2048;

  std::unique_ptr<AudioSource> inner_;
  int16_t in_[kInputFrames * kAudioChannels];
  size_t in_len_ = 0;
  double position_ = 0.0;  // 下一个输出帧对应的输入位置（浮点帧号，相对 in_）
  double step_ = 1.0;      // 每个输出帧前进多少输入帧 = 源速率 / 目标速率
};

/**
 * 重采样的自检测试：合成 1 秒 44100Hz 的 440Hz 正弦，经重采样源输出 48000Hz，
 * 用过零点统计估计输出频率。
 *
 * 为什么要有它：音调偏高的根因是「无声的」——数据被当成 48kHz 播了。自检把
 * 「输出是不是 440Hz」变成真机日志里的一个数字，而不是只能靠耳朵判断。
 */
std::string ResamplerSelfTest();

/**
 * 从内存里的**完整 WAV** 构造音源（KOE 语音走这条）。
 *
 * 上游 `VoiceSample::Decode()` 返回的就是内存中的 RIFF WAV：xclannad 的
 * OVKVoiceSample/NWKVoiceSample 用 Ogg Vorbis 解码出 PCM 后，再调用
 * `VoiceSample::MakeWavHeader` 把 WAV 头拼在缓冲区开头。所以这里只需要把这块
 * 内存包成 FILE*（fmemopen），就能复用与文件路径完全相同的解码 + 重采样链路。
 *
 * 调用方可以在返回后立刻释放自己的缓冲：音源内部复制了一份。
 */
std::unique_ptr<AudioSource> OpenMemoryWavSource(const void* data, size_t length);

class AudioEngine {
 public:
  static AudioEngine& Instance();

  /** 打开 AAudio 输出流并启动解码线程。可重复调用。 */
  bool Start();
  void Shutdown();
  bool IsRunning() const { return running_; }
  /** 最近一次启动失败的原因；成功时为空。 */
  const std::string& LastError() const { return last_error_; }

  /**
   * 从已打开的只读 fd 构造音源。extension 用于选择解码器（wav / nwa / ogg）。
   * 内部 fdopen 后交给 xclannad；失败返回 nullptr。
   */
  std::unique_ptr<AudioSource> OpenSource(int fd, const std::string& extension);

  void Play(int channel, std::unique_ptr<AudioSource> source, bool loop, int volume);
  void Stop(int channel);
  void SetVolume(int channel, int volume);  // 0..255
  /**
   * 挂起/恢复音频输出（黑屏、应用进后台；见 native-bridge.cpp 的
   * SetEngineSuspended）。
   *
   * 挂起时不仅静音，还会把 AAudio 数据回调停掉——只静音的话，声卡回调仍会
   * 每秒唤醒几百次 CPU，黑屏期间白白耗电。恢复后各通道从原位置继续：环形缓冲里
   * 已解码的内容不丢，听感上等于"按了暂停"，而不是重播或截断。
   */
  void SetSuspended(bool suspended);
  bool IsSuspended() const { return suspended_.load(std::memory_order_relaxed); }

  // 在 duration_ms 内把音量平滑过渡到 target_volume（0..255）。duration 为 0
  // 表示立即生效。混音在音频回调里按块插值，不需要额外的线程或定时器。
  void FadeVolume(int channel, int target_volume, int duration_ms);
  // 音量淡出到 0，**并在 duration_ms 到点时真正停止通道**。
  // 语义对齐 SDL 端的 Mix_FadeOutMusic：RLVM 的 `bgmFadeOutEx` 会推一个
  // WaitLongOperation 等 `BgmStatus()==0`，而 BgmStatus 就是本引擎的 IsPlaying；
  // 只做音量淡出而不停通道 ⇒ 那个"等"永远不返回（相册 Scene 回想必卡死）。
  void FadeOutAndStop(int channel, int duration_ms);
  bool IsPlaying(int channel) const;

  /**
   * 音频分组控制（UI「音频」面板）：
   *   voice_pct —— 语音（KOE，通道 24）增益百分比 0..100
   *   bgm_pct   —— BGM（通道 30）增益百分比 0..100
   *   duck_pct  —— **人声播放时**把 BGM 降到的百分比 0..100（100 = 不降）
   *
   * 三者都是**乘在**游戏自身音量之上的额外一层（类似系统混音器），不影响
   * `bgm_volume_script/mod` 那套语义；鸭子跟随"语音通道是否在播"自动起落，
   * 并用一次回调内的小步长平滑，避免开关瞬间的"抽气"声。
   */
  void SetAudioMix(int voice_pct, int bgm_pct, int duck_pct);
  int mix_voice_pct() const { return mix_voice_pct_.load(std::memory_order_relaxed); }
  int mix_bgm_pct() const { return mix_bgm_pct_.load(std::memory_order_relaxed); }
  int mix_duck_pct() const { return mix_duck_pct_.load(std::memory_order_relaxed); }
  bool mix_voice_playing() const { return mix_voice_playing_.load(std::memory_order_relaxed); }

  struct Stats {
    unsigned long long callbacks = 0;
    unsigned long long frames_rendered = 0;
    int peak_amplitude = 0;   // 回调中见过的最大绝对值，用于判断是否真的出声
    int active_channels = 0;
  };
  Stats GetStats() const;
  uint32_t MovieFramesMixed() const {
    return movie_frames_mixed_.load(std::memory_order_relaxed);
  }
  void ResetPeak();

  // 下面两个仅供音频回调使用。它们被公开只是为了不在头文件里引入 AAudio 类型——
  // 调用者只有 RenderCallback 一个。
  void MixInto(int16_t* out, int16_t* scratch, int32_t frames, int* peak);
  void NoteCallbackFrames(int32_t frames, int peak);

 private:
  AudioEngine() = default;
  ~AudioEngine();
  void ShutdownLocked();
  AudioEngine(const AudioEngine&) = delete;
  AudioEngine& operator=(const AudioEngine&) = delete;

  struct Channel;
  void DecoderLoop();

  std::vector<std::unique_ptr<Channel>> channels_;
  static_assert(std::atomic<uint32_t>::is_always_lock_free);
  std::atomic<uint32_t> movie_frames_mixed_{0};
  std::atomic<bool> running_{false};
  std::atomic<bool> shutdown_requested_{false};
  std::atomic<bool> suspended_{false};
  // 分组增益（百分数）与鸭子状态。`mix_duck_cur_pct_` 只在音频回调线程里读写。
  std::atomic<int> mix_voice_pct_{100};
  std::atomic<int> mix_bgm_pct_{100};
  std::atomic<int> mix_duck_pct_{100};
  std::atomic<bool> mix_voice_playing_{false};
  int mix_duck_cur_pct_ = 100;
  std::string last_error_;
  void* stream_ = nullptr;   // AAudioStream*
  // Only control threads take this mutex. The AAudio callback never does.
  std::mutex stream_mutex_;
  std::thread decoder_thread_;

  std::atomic<unsigned long long> callbacks_{0};
  std::atomic<unsigned long long> frames_rendered_{0};
  std::atomic<int> peak_amplitude_{0};
};

}  // namespace rlvm_android

#endif  // RLVM_APP_SRC_MAIN_CPP_ANDROID_AUDIO_ENGINE_H_
