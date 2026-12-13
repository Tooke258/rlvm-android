#include "android/android_system.h"
#include "android/game_clock.h"

#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>
#include <typeinfo>

#include "android/android_graphics.h"
#include "android/app_log.h"
#include "android/mov_player.h"
#include "android/audio_engine.h"
#include "android/font_engine.h"
#include "android/game_file_system.h"
#include "utf8cpp/utf8.h"
#include "libreallive/gameexe.h"
#include "machine/rlmachine.h"
#include "machine/long_operation.h"
#include "systems/base/colour.h"
#include "systems/base/selection_element.h"
#include "systems/base/platform.h"
#include "systems/base/voice_archive.h"

namespace {

// 合帧策略：见头文件 SetDirtyGateEnabled() 的说明。
//
// **默认关闭**（= 每轮无条件合帧，即 v0.2.0 的行为）。原因：BeginFrame() 每帧先把
// 帧缓冲填成不透明黑，再靠 DrawFrame() 把 DC0 blit 回去；若某次合帧恰好落在
// "DC0 被清空、内容尚未画上"的瞬间（过场、加载立绘时很常见），这张黑帧会一直显示到
// **下一次被标脏**为止（实测 200ms~3s 的整屏黑）。v0.2.0 每轮都合帧，同样的空状态
// 下一轮（~6ms）就被正确内容覆盖，所以看不出来。
//
// 关掉闸门只损失"跳过重复合帧"这部分收益；D-022 的另一半（blit 不透明快路径）
// 仍然保留，单次合帧成本依旧远低于 v0.2.0。诊断文件可用 dirty_gate=1 打开做 A/B。
std::atomic<bool> g_dirty_gate{false};

// 合帧时机（见 android_system.h 的说明）：0 = 现行为（脚本之后合成），
// 1 = 上游次序（脚本之前合成，永不合成"重置后未重建"的中间态）。
std::atomic<bool> g_refresh_before_run{false};

/** 取 UTF-8 串的第一个码点。 */
bool FirstCodepoint(const std::string& text, uint32_t& codepoint) {
  if (text.empty()) return false;
  std::string::const_iterator it = text.begin();
  const std::string::const_iterator end = text.end();
  try {
    codepoint = utf8::next(it, end);
  } catch (...) {
    return false;
  }
  return true;
}

}  // namespace

void SetDirtyGateEnabled(bool enabled) { g_dirty_gate.store(enabled); }

bool IsDirtyGateEnabled() { return g_dirty_gate.load(); }

void SetRefreshBeforeRun(bool enabled) { g_refresh_before_run.store(enabled); }

bool IsRefreshBeforeRun() { return g_refresh_before_run.load(); }

// ---------------------------------------------------------------------------
// AndroidEventSystem
// ---------------------------------------------------------------------------

AndroidEventSystem::AndroidEventSystem(Gameexe& gexe)
    : EventSystem(gexe),
      mouse_pos_(Point(0, 0)),
      last_mouse_move_ticks_(0) {}

void AndroidEventSystem::PostTouchEvent(int action, const Point& position) {
  PostTouchEvent(action, position, 1);
}

void AndroidEventSystem::PostTouchEvent(int action,
                                        const Point& position,
                                        int buttons) {
  std::lock_guard<std::mutex> lock(queue_mutex_);
  // 引擎没在跑（或已经停止）时事件会堆积；留一个上限，丢掉最旧的。
  constexpr size_t kMaxPending = 64;
  if (pending_.size() >= kMaxPending) pending_.erase(pending_.begin());
  pending_.push_back(PendingTouch{action, position, buttons});
}

void AndroidEventSystem::PostKeyEvent(int rl_key_code, bool pressed) {
  std::lock_guard<std::mutex> lock(queue_mutex_);
  constexpr size_t kMaxPendingKeys = 32;
  if (pending_keys_.size() >= kMaxPendingKeys) {
    pending_keys_.erase(pending_keys_.begin());
  }
  pending_keys_.push_back(PendingKey{rl_key_code, pressed});
}

void AndroidEventSystem::PostWheelEvent(int delta) {
  if (delta == 0) return;
  std::lock_guard<std::mutex> lock(queue_mutex_);
  constexpr size_t kMaxPendingWheels = 32;
  if (pending_wheels_.size() >= kMaxPendingWheels) {
    pending_wheels_.erase(pending_wheels_.begin());
  }
  pending_wheels_.push_back(PendingWheel{delta});
}

/** 按位掩码设置某个鼠标键的状态，并派发事件（语义与上游 SDL 后端一致）。 */
void AndroidEventSystem::ApplyButtonState(RLMachine& machine,
                                          int button,
                                          int state,
                                          int button_mask) {
  if ((button_mask & (button == 1 ? 1 : 2)) == 0) return;
  script_keys_.OnButton(button, state == 1);
  if (button == 1) {
    button1_state_ = state;
  } else {
    button2_state_ = state;
  }
  DispatchEvent(machine,
                std::bind(&EventListener::MouseButtonStateChanged,
                          std::placeholders::_1,
                          button == 1 ? MOUSE_LEFT : MOUSE_RIGHT,
                          // 必须是真实的按下/松开状态，不能像 SDL 的注入 API 那样
                          // 两个都传 1：正文推进（PauseLongOperation）只在
                          // !pressed（松开）时结束，传错就表现为「点击没有任何输出」。
                          state == 1));
}

void AndroidEventSystem::ExecuteEventSystem(RLMachine& machine) {
  // 把 UI 线程投递的触摸事件注入引擎。
  //
  // 语义与上游 SDL 后端一致（sdl_event_system.cc）：
  //   InjectMouseDown  -> button1 = 1（按住）
  //   InjectMouseUp    -> button1 = 2（按下并抬起，脚本据此判定「点击完成」）
  //   FlushMouseClicks -> 清零（脚本用 FlushClick 清除已消费的点击）
  // 本作标题菜单就是靠 GetCursorPos 的第 3 个返回值 == 2 来判断点击的。
  std::vector<PendingTouch> events;
  {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    events.swap(pending_);
  }
  click_seen_ = false;  // 新一帧：本帧是否有按下由下面注入时置位

  for (size_t i = 0; i < events.size(); ++i) {
    const PendingTouch& event = events[i];
    auto& movie = rlvm_android::MovPlayer::Instance();
    if (opening_.ConsumeTouch(event.action, movie.playing())) {
      if (event.action == 0) {
        movie.Stop();
        rlvm_android::AppendAppLogLine("mov: 点击跳过影片");
      }
      continue;
    }

    // 同一批里「按下」紧接着「抬起」时，把抬起推迟到下一帧：
    // RealLive 脚本经常先看 button == 1（按住）再看 == 2（已松开），
    // 一帧内合并掉会让它永远看不到「按住」这个状态。
    if (event.action == 2 && i > 0 && events[i - 1].action == 0) {
      std::lock_guard<std::mutex> lock(queue_mutex_);
      pending_.insert(pending_.begin(), events.begin() + i, events.end());
      break;
    }

    // 位置先行：按钮按下/抬起都发生在某个坐标上，事件回调需要一致的鼠标位置。
    InjectMouseMovement(machine, event.position);
    if (event.action == 0) {
      click_seen_ = true;
      click_pos_ = event.position;
      ApplyButtonState(machine, 1, 1, event.buttons);
      ApplyButtonState(machine, 2, 1, event.buttons);
    } else if (event.action == 2) {
      if (event.buttons == 2 && script_keys_.ConvertLongPress())
        button1_state_ = 0;
      ApplyButtonState(machine, 1, 2, event.buttons);
      ApplyButtonState(machine, 2, 2, event.buttons);
    }
    __android_log_print(ANDROID_LOG_INFO, "rlvm-input",
                        "touch action=%d at %d,%d buttons=%d (b1=%d b2=%d)",
                        event.action, event.position.x(), event.position.y(),
                        event.buttons, button1_state_, button2_state_);
  }

  // 按键事件（v0.2.1 T7.2）：与触摸同批注入，语义与上游 SDL 后端一致——
  // 先更新 Shift/Ctrl 的按住状态（ShiftPressed()/CtrlPressed() 要用），
  // 再把事件广播给 EventListener（长操作、Ctrl 跳过等都在上面）。
  std::vector<PendingKey> keys;
  {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    keys.swap(pending_keys_);
  }
  for (const PendingKey& key : keys) {
    if (key.code == RLKEY_LSHIFT || key.code == RLKEY_RSHIFT) {
      shift_pressed_ = key.pressed;
    } else if (key.code == RLKEY_LCTRL || key.code == RLKEY_RCTRL) {
      if (opening_.ConsumeCtrl(key.code == RLKEY_RCTRL, key.pressed)) continue;
    }
    script_keys_.OnKey(key.code, key.pressed);
    if (key.code >= 0 && key.code < kMaxKeyCode) key_held_[key.code] = key.pressed;
    // 诊断（对应 docs/INPUT-KEY-RECON.md §2 的实验 B）：按键是"被当前 long op 吃掉"，
    // 还是"当时栈顶根本没有 long op（脚本在跑 → DispatchEvent 直接丢弃）"。
    {
      std::shared_ptr<LongOperation> op = machine.CurrentLongOperation();
      __android_log_print(ANDROID_LOG_INFO, "rlvm-input",
                          "key code=%d pressed=%d longop=%s", key.code,
                          key.pressed ? 1 : 0,
                          op ? typeid(*op).name() : "none");
    }
    DispatchEvent(machine, std::bind(&EventListener::KeyStateChanged,
                                     std::placeholders::_1,
                                     static_cast<KeyCode>(key.code),
                                     key.pressed));
  }

  // 滚轮事件：与 SDL 后端同一条路 —— 也是按 MouseButtonStateChanged 派发，
  // 只是键码用 MOUSE_WHEELUP / MOUSE_WHEELDOWN（log/回想的唯一触发器）。
  std::vector<PendingWheel> wheels;
  {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    wheels.swap(pending_wheels_);
  }
  for (const PendingWheel& w : wheels) {
    const MouseButton button = w.delta > 0 ? MOUSE_WHEELUP : MOUSE_WHEELDOWN;
    __android_log_print(ANDROID_LOG_INFO, "rlvm-input",
                        "wheel delta=%d -> %s", w.delta,
                        w.delta > 0 ? "WHEELUP(back)" : "WHEELDOWN(forward)");
    DispatchEvent(machine, std::bind(&EventListener::MouseButtonStateChanged,
                                     std::placeholders::_1, button, true));
  }
}

// 上游帧计数器用 float 存毫秒，使用相对时间以免绝对时间损失精度。
unsigned int AndroidEventSystem::GetTicks() const {
  return static_cast<unsigned int>(rlvm_android::game_clock.Millis());
}

void AndroidEventSystem::Wait(unsigned int milliseconds) const {
  std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

bool AndroidEventSystem::ShiftPressed() const { return shift_pressed_; }

void AndroidEventSystem::BeginOpening() {
  opening_.Begin();
  script_keys_.OnKey(RLKEY_LCTRL, false);
  script_keys_.OnKey(RLKEY_RCTRL, false);
  key_held_[RLKEY_LCTRL] = key_held_[RLKEY_RCTRL] = false;
  FlushMouseClicks();
}

bool AndroidEventSystem::CtrlPressed() const { return opening_.ctrl(); }

bool AndroidEventSystem::IsKeyHeld(int rl_key_code) const {
  return rl_key_code >= 0 && rl_key_code < kMaxKeyCode && key_held_[rl_key_code];
}

bool AndroidEventSystem::IsMouseButtonHeld(int button) const {
  // button1_state_ / button2_state_ 的语义与 SDL 注入一致：1 = 按住中，2 = 刚抬起。
  if (button == 1) return button1_state_ == 1;
  if (button == 2) return button2_state_ == 1;
  return false;
}

Point AndroidEventSystem::GetCursorPos() { return mouse_pos_; }

void AndroidEventSystem::GetCursorPos(Point& position, int& button1, int& button2) {
  position = mouse_pos_;
  button1 = button1_state_;
  button2 = button2_state_;
}

void AndroidEventSystem::FlushMouseClicks() {
  script_keys_.Clear();
  button1_state_ = 0;
  button2_state_ = 0;
}

unsigned int AndroidEventSystem::TimeOfLastMouseMove() {
  return last_mouse_move_ticks_;
}

void AndroidEventSystem::InjectMouseMovement(RLMachine& machine, const Point& loc) {
  mouse_pos_ = loc;
  last_mouse_move_ticks_ = GetTicks();
  BroadcastEvent(machine,
                 std::bind(&EventListener::MouseMotion, std::placeholders::_1, loc));
}

void AndroidEventSystem::InjectMouseDown(RLMachine& machine) {
  ApplyButtonState(machine, 1, 1, 1);
}

void AndroidEventSystem::InjectMouseUp(RLMachine& machine) {
  ApplyButtonState(machine, 1, 2, 1);
}

// ---------------------------------------------------------------------------
// AndroidTextSystem
// ---------------------------------------------------------------------------

AndroidTextSystem::AndroidTextSystem(System& system, Gameexe& gexe)
    : TextSystem(system, gexe) {}

std::shared_ptr<TextWindow> AndroidTextSystem::GetTextWindow(
    int text_window_number) {
  static bool logged = false;
  if (!logged) {
    logged = true;
    __android_log_print(ANDROID_LOG_INFO, "rlvm-font",
                        "GetTextWindow called (first window=%d)",
                        text_window_number);
  }
  WindowMap::iterator it = text_window_.find(text_window_number);
  if (it != text_window_.end()) return it->second;

  std::shared_ptr<TextWindow> window(
      new AndroidTextWindow(system_, text_window_number));
  text_window_[text_window_number] = window;
  return window;
}

Size AndroidTextSystem::RenderGlyphOnto(const std::string& current,
                                        int font_size,
                                        bool italic,
                                        const RGBColour& font_colour,
                                        const RGBColour* shadow_colour,
                                        int insertion_point_x,
                                        int insertion_point_y,
                                        const std::shared_ptr<Surface>& destination) {
  // current 是 UTF-8 字符串（通常一个字符）。取第一个码点交给字体引擎。
  uint32_t codepoint = 0;
  if (!FirstCodepoint(current, codepoint)) return Size(0, 0);

  rlvm_android::FontEngine& fonts = rlvm_android::FontEngine::Instance();
  // 上游只用了斜体（TTF_STYLE_ITALIC），不合成加粗，这里保持一致。
  const rlvm_android::GlyphBitmap* glyph =
      fonts.Rasterize(codepoint, font_size, italic, false);
  if (glyph == nullptr) return Size(0, 0);

  // 目标表面尺寸：行高夹紧要按它算（见下面 baseline 的说明）。
  int target_size_w = -1, target_size_h = -1;
  if (const AndroidSurface* probe_target =
          dynamic_cast<const AndroidSurface*>(destination.get())) {
    target_size_w = probe_target->GetSize().width();
    target_size_h = probe_target->GetSize().height();
  }
  static int rendered = 0;
  if (++rendered <= 5) {
    // 关键判据：字形位图里到底有没有墨迹。既然已经确认「文本窗口在合成、坐标也对」，
    // 文字看不见就只剩三种可能：位图是空的、颜色不对、或写到了别的表面上。
    size_t ink = 0;
    int max_coverage = 0;
    for (uint8_t value : glyph->coverage) {
      if (value != 0) {
        ++ink;
        if (value > max_coverage) max_coverage = value;
      }
    }
    __android_log_print(ANDROID_LOG_INFO, "rlvm-font",
                        "RenderGlyphOnto #%d codepoint=U+%04X size=%d at (%d,%d) "
                        "bitmap=%dx%d ink=%zu max_cov=%d colour=(%d,%d,%d)",
                        rendered, codepoint, font_size, insertion_point_x,
                        insertion_point_y, glyph->width, glyph->height, ink,
                        max_coverage, font_colour.r(), font_colour.g(),
                        font_colour.b());
  }

  AndroidSurface* target = dynamic_cast<AndroidSurface*>(destination.get());
  if (target == nullptr) return Size(0, 0);

  // 按**基线**摆放字形：insertion_point 的 y 是这一行的顶部，先加 ascent 得到基线，
  // 再减去 bitmap_top 得到位图顶。按位图左上角摆会让不同高度的字各自贴顶线。
  // 但 FreeType 报的行高（asc+desc）经常**大于**游戏给这一行的盒子（真机探针：
  // size=18 时 asc=21 desc=6=27，而 LOAD 列表那一行的文本表面只有 165x18），
  // 照原样加 ascent 会把基线推到盒子中线以下——看上去就是「文字顶部贴中线」。
  // 这里把行高**按盒子夹紧**：盒子够高（对话框那种）时数值不变，只修正这类紧凑行。
  int line_ascent = glyph->ascent;
  int line_descent = glyph->descent;
  if (target_size_h > 0 && line_ascent + line_descent > target_size_h) {
    const int total = line_ascent + line_descent;
    line_ascent = std::max(1, target_size_h * line_ascent / total);
    line_descent = target_size_h - line_ascent;
  }
  const int baseline = insertion_point_y + line_ascent;
  // ASCII 现在是「半角定宽格」（见 FontEngine::Advance），字墨要在格内**居中**，
  // 否则窄字形（i/l/.）会贴着格子左边、看起来疏密不均；非 ASCII 仍按 bearing 摆。
  const int origin_x =
      codepoint < 0x80
          ? insertion_point_x + std::max(0, (glyph->advance - glyph->width) / 2)
          : insertion_point_x + glyph->bearing_x;
  int origin_y = baseline - glyph->bearing_y;
  // 再把位图夹回盒子内：夹紧行高后，个别字形会稍微跑到盒子上沿外（真机反馈：
  // 「顶上被截断了一点」）——这行把它压回盒子里，保持"行顶对齐"的观感。
  if (target_size_h > 0) {
    const int box_top = insertion_point_y;
    const int box_bottom = insertion_point_y + target_size_h;
    if (origin_y < box_top) origin_y = box_top;
    if (glyph->height <= target_size_h && origin_y + glyph->height > box_bottom) {
      origin_y = box_bottom - glyph->height;
    }
  }

  // 与上游 SDLTextSystem 相同的做法：阴影先画在 (+2, +2)，再把字形画在原点。
  if (shadow_colour != nullptr && font_shadow() != 0) {
    target->BlendCoverage(glyph->coverage.data(), glyph->width, glyph->height,
                          origin_x + 2, origin_y + 2, *shadow_colour);
  }
  target->BlendCoverage(glyph->coverage.data(), glyph->width, glyph->height,
                        origin_x, origin_y, font_colour);
  // 字体探针（font_probe=1）：每次渲染一行，含目标盒子与最终 origin。
  // 查「选项图标不见了 / 文字被裁」时，看这里有没有 origin 被夹到盒子外或高度超盒。
  if (rlvm_android::FontProbeEnabled()) {
    __android_log_print(ANDROID_LOG_INFO, "rlvm-font",
                        "font-probe: cp=U+%04X size=%d ins=(%d,%d) box=%dx%d "
                        "glyph=%dx%d adv=%d origin=(%d,%d) clamp_asc=%d",
                        codepoint, font_size, insertion_point_x,
                        insertion_point_y, target_size_w, target_size_h,
                        glyph->width, glyph->height, glyph->advance, origin_x,
                        origin_y, (glyph->ascent != line_ascent) ? 1 : 0);
  }

  // 返回「推进量 × 行高」：调用方用宽度推进插入点、用高度换行。
  // 返回位图尺寸会让每个字的推进量各不相同（字距忽宽忽窄）。
  return Size(glyph->advance, line_ascent + line_descent);
}

int AndroidTextSystem::GetCharWidth(int size, uint16_t codepoint) {
  static int measured = 0;
  if (++measured <= 5) {
    __android_log_print(ANDROID_LOG_INFO, "rlvm-font",
                        "GetCharWidth #%d codepoint=U+%04X size=%d", measured,
                        codepoint, size);
  }
  return rlvm_android::FontEngine::Instance().Advance(codepoint, size);
}

// ---------------------------------------------------------------------------
// AndroidTextWindow
// ---------------------------------------------------------------------------

void AndroidTextWindow::Execute() {
  TextWindow::Execute();
  UpdateWindowAnimation();
}

void AndroidTextWindow::UpdateWindowAnimation() {
  if (!animation_.NeedsUpdate(is_visible())) return;
  const auto& text = static_cast<AndroidTextSystem&>(system().text());
  if (animation_.Update(is_visible(), system().event().GetTicks(),
                        text.WindowAnimationsEnabled(), system().ShouldFastForward()))
    system().graphics().MarkScreenAsDirty(GUT_TEXTSYS);
}

void AndroidTextWindow::Render(std::ostream* tree) {
  // A Grp snapshot can precede the next Execute. Synchronize only the
  // target here so both snapshots within one tick use the same opacity.
  if (animation_.TargetChanged(is_visible())) UpdateWindowAnimation();
  if (!animation_.Active()) {
    TextWindow::Render(tree);
    return;
  }
  if (!animation_.opacity()) return;
  auto& transform = static_cast<AndroidGraphicsSystem&>(system().graphics()).window_transform;
  struct Restore {
    rlvm_android::WindowTransform& ref;
    rlvm_android::WindowTransform saved;
    ~Restore() { ref = saved; }
  } restore{transform, transform};
  const Rect box = GetWindowRect();
  transform = {box.y() + box.height() / 2, animation_.opacity()};
  RenderContents(tree, true);
}

AndroidTextWindow::AndroidTextWindow(System& system, int window_num)
    : TextWindow(system, window_num) {
  auto window = system.gameexe()("WINDOW", window_num);
  animation_.open = {window("OPEN_ANM_MOD").ToInt(0),
                     window("OPEN_ANM_TIME").ToInt(0)};
  animation_.close = {window("CLOSE_ANM_MOD").ToInt(0),
                      window("CLOSE_ANM_TIME").ToInt(0)};
  // 文字看不见的根因就是这一行：基类构造函数只设置了 default_colour_
  //（SetDefaultTextColor(gexe("COLOR_TABLE", 0))，本作是白 255,255,255），
  // 而 font_colour_ 要等 ClearWin() 才会 = default_colour_。游戏在第一条文字
  // 出现前并不一定调用 ClearWin，于是字形一直用 RGBColour 默认构造出的黑色绘制——
  // 表现为「字体预览、正文文字全部纯黑不可见」。
  // 这里在构造完成时就把当前色对齐到默认色，不依赖游戏是否清过窗口。
  font_colour_ = default_colour_;
  __android_log_print(ANDROID_LOG_INFO, "rlvm-font",
                      "text window #%d colour after ctor: default=(%d,%d,%d) font=(%d,%d,%d)",
                      window_num, default_colour_.r(), default_colour_.g(),
                      default_colour_.b(), font_colour_.r(), font_colour_.g(),
                      font_colour_.b());
}

void AndroidTextWindow::SetFontColor(const std::vector<int>& colour_data) {
  TextWindow::SetFontColor(colour_data);
  __android_log_print(ANDROID_LOG_INFO, "rlvm-font",
                      "SetFontColor(%zu values) -> font=(%d,%d,%d)",
                      colour_data.size(), font_colour_.r(), font_colour_.g(),
                      font_colour_.b());
}

std::shared_ptr<Surface> AndroidTextWindow::GetTextSurface() {
  if (!text_surface_) {
    text_surface_ = system().graphics().BuildSurface(system().graphics().screen_size());
    if (text_surface_) text_surface_->Fill(RGBAColour(0, 0, 0, 0));
  }
  return text_surface_;
}

std::shared_ptr<Surface> AndroidTextWindow::GetNameSurface() {
  if (!name_surface_) {
    name_surface_ = system().graphics().BuildSurface(system().graphics().screen_size());
    if (name_surface_) name_surface_->Fill(RGBAColour(0, 0, 0, 0));
  }
  return name_surface_;
}

/**
 * 名字框。基类会把 name_surface_ 合成到名字框位置上，所以这里只要把名字
 * 光栅化进 name_surface_ 即可——之前这里是空实现，名字因此从未出现。
 */
void AndroidTextWindow::RenderNameInBox(const std::string& utf8str) {
  rlvm_android::FontEngine& fonts = rlvm_android::FontEngine::Instance();
  const int size = font_size_in_pixels();

  // 第一遍：拆码点并量尺寸。
  struct Item {
    const rlvm_android::GlyphBitmap* glyph;
    int x;
  };
  std::vector<Item> items;
  int pen_x = 0;
  int line_height = size;
  for (size_t i = 0; i < utf8str.size();) {
    uint32_t codepoint = static_cast<unsigned char>(utf8str[i]);
    size_t length = 1;
    if (codepoint >= 0xF0) { length = 4; codepoint &= 0x07; }
    else if (codepoint >= 0xE0) { length = 3; codepoint &= 0x0F; }
    else if (codepoint >= 0xC0) { length = 2; codepoint &= 0x1F; }
    for (size_t k = 1; k < length && i + k < utf8str.size(); ++k) {
      codepoint = (codepoint << 6) |
                  (static_cast<unsigned char>(utf8str[i + k]) & 0x3F);
    }
    i += length;

    const rlvm_android::GlyphBitmap* glyph =
        fonts.Rasterize(codepoint, size, false, false);
    if (glyph == nullptr) continue;
    if (glyph->ascent + glyph->descent > line_height) {
      line_height = glyph->ascent + glyph->descent;
    }
    items.push_back(Item{glyph, pen_x});
    pen_x += glyph->advance;
  }

  // 关键：名字表面必须**按名字自身尺寸**分配。名字框的插入点是用
  // name_surface->GetSize() 算出来的，拿整屏 800x600 去算会被推到屏幕外，
  // 表现就是「名字永远不出现」。
  const int width = std::max(1, pen_x);
  name_surface_ = system().graphics().BuildSurface(Size(width, line_height));
  AndroidSurface* target = dynamic_cast<AndroidSurface*>(name_surface_.get());
  if (target == nullptr) return;
  target->Fill(RGBAColour(0, 0, 0, 0));

  const int baseline = items.empty() ? 0 : items.front().glyph->ascent;
  for (const Item& item : items) {
    const int origin_x = item.x + item.glyph->bearing_x;
    const int origin_y = baseline - item.glyph->bearing_y;
    target->BlendCoverage(item.glyph->coverage.data(), item.glyph->width,
                          item.glyph->height, origin_x, origin_y, font_colour_);
  }
}

void AndroidTextWindow::DisplayRubyText(const std::string& /*utf8str*/) {}

// 选择肢（剧情选择枝 / はい・いいえ）的文字渲染。
//
// 这里以前是空实现，后果是：选项长操作会正常停下来等点击，但**选项一个字都看不见**
// ——真机上表现为「框在、点击位置也对，但没有任何选项文字」（老日志里的
// "选项图标不见了但点击映射还在" 就是这个）。上游 SDL 后端会为每个选项
// 渲染一张 Surface 再包成 SelectionElement 交给基类绘制/命中，这里照同一套做，
// 只是光栅化走我们自己的 FontEngine（与 RenderNameInBox 同一条路径）。
void AndroidTextWindow::AddSelectionItem(const std::string& utf8str,
                                         int selection_id) {
  rlvm_android::FontEngine& fonts = rlvm_android::FontEngine::Instance();
  const int size = font_size_in_pixels();

  struct Item {
    const rlvm_android::GlyphBitmap* glyph;
    int x;
  };
  std::vector<Item> items;
  int pen_x = 0;
  int line_height = size;
  for (size_t i = 0; i < utf8str.size();) {
    uint32_t codepoint = static_cast<unsigned char>(utf8str[i]);
    size_t length = 1;
    if (codepoint >= 0xF0) {
      length = 4;
      codepoint &= 0x07;
    } else if (codepoint >= 0xE0) {
      length = 3;
      codepoint &= 0x0F;
    } else if (codepoint >= 0xC0) {
      length = 2;
      codepoint &= 0x1F;
    }
    for (size_t k = 1; k < length && i + k < utf8str.size(); ++k) {
      codepoint =
          (codepoint << 6) | (static_cast<unsigned char>(utf8str[i + k]) & 0x3F);
    }
    i += length;

    const rlvm_android::GlyphBitmap* glyph =
        fonts.Rasterize(codepoint, size, false, false);
    if (glyph == nullptr) continue;
    if (glyph->ascent + glyph->descent > line_height) {
      line_height = glyph->ascent + glyph->descent;
    }
    items.push_back(Item{glyph, pen_x});
    pen_x += glyph->advance;
  }

  std::shared_ptr<Surface> normal = system().graphics().BuildSurface(
      Size(std::max(1, pen_x), std::max(1, line_height)));
  AndroidSurface* target = dynamic_cast<AndroidSurface*>(normal.get());
  if (target == nullptr) return;
  target->Fill(RGBAColour(0, 0, 0, 0));

  const int baseline = items.empty() ? 0 : items.front().glyph->ascent;
  for (const Item& item : items) {
    target->BlendCoverage(item.glyph->coverage.data(), item.glyph->width,
                          item.glyph->height, item.x + item.glyph->bearing_x,
                          baseline - item.glyph->bearing_y, font_colour_);
  }

  // 位置取当前文字插入点（与 SDL 后端一致），并把插入点往下推一行，
  // 多个选项才会一列排开而不是叠在一起。
  const Point position = GetTextSurfaceRect().origin() +
                         Size(text_insertion_point_x_, text_insertion_point_y_);

  // 高亮图暂用同一张（选中时不至于画不出来）；后续要反色高亮在这里换即可。
  std::unique_ptr<SelectionElement> element(new SelectionElement(
      system(), normal, normal, selectionCallback(), selection_id, position));
  text_insertion_point_y_ += (font_size_in_pixels_ + y_spacing_ + ruby_size_);
  selections_.push_back(std::move(element));
}

void AndroidTextWindow::ClearWin() {
  // 必须调用基类：上游在这里做 font_colour_ = default_colour_（以及重置文字插入点）。
  // 之前漏掉它，后果是默认色（白）从未生效、字形全按构造时的黑色绘制，
  // 而且插入点不重置（所有字形都画在 (0,0) 附近）。
  TextWindow::ClearWin();
  if (text_surface_) text_surface_->Fill(RGBAColour(0, 0, 0, 0));
  if (name_surface_) name_surface_->Fill(RGBAColour(0, 0, 0, 0));
}

// ---------------------------------------------------------------------------
// AndroidSoundSystem（AAudio，见 docs/DECISIONS.md D-004）
// ---------------------------------------------------------------------------

namespace {

constexpr char kAudioTag[] = "rlvm-audio";

// BGM 单独占用一个引擎通道：对应上游用 Mix_HookMusic 维护的独立音乐流。
// RLVM 自己的通道 0..23（WAV/SE）与 24（KOE）直接一对一映射。
constexpr int kBgmEngineChannel = 30;
// 分组控制（UI「音频」面板）按通道号归属分组，两处常量必须一致：
static_assert(KOE_CHANNEL == rlvm_android::kEngineChannelKoe,
              "语音通道号与 audio_engine.h 的 kEngineChannelKoe 不一致");
static_assert(kBgmEngineChannel == rlvm_android::kEngineChannelBgm,
              "BGM 通道号与 audio_engine.h 的 kEngineChannelBgm 不一致");

/** 从文件标识里取小写扩展名，用于选择解码器。 */
std::string ExtensionOf(const std::string& file_id) {
  const size_t dot = file_id.find_last_of('.');
  if (dot == std::string::npos || dot + 1 >= file_id.size()) return std::string();
  std::string extension = file_id.substr(dot + 1);
  for (char& c : extension) c = static_cast<char>(tolower(c));
  return extension;
}

}  // namespace

AndroidSoundSystem::AndroidSoundSystem(System& system) : SoundSystem(system) {}

int AndroidSoundSystem::CurrentBgmVolume() {
  return compute_channel_volume(bgm_volume_script(), bgm_volume_mod());
}

void AndroidSoundSystem::ApplyChannelVolume(int channel) {
  // 与 SDL 后端一致：BGM 用 bgm_volume_mod，语音通道用 KoeVolume_mod，
  // 其余（WAV/SE）用 pcm_volume_mod。
  int system_volume = pcm_volume_mod();
  if (channel == kBgmEngineChannel) {
    system_volume = bgm_volume_mod();
  } else if (channel == KOE_CHANNEL) {
    system_volume = GetKoeVolume_mod();
  }
  rlvm_android::AudioEngine::Instance().SetVolume(
      channel, compute_channel_volume(GetChannelVolume(channel), system_volume));
}

void AndroidSoundSystem::PlayOnChannel(int engine_channel,
                                       const std::string& file_name,
                                       bool loop,
                                       int volume) {
  // 与图像加载同样的路径：先经查找层定位（SAF 下是不透明标识），再用 fd 读取。
  const boost::filesystem::path file_id =
      system().FindFile(file_name, SOUND_FILETYPES);
  if (file_id.empty()) {
    __android_log_print(ANDROID_LOG_WARN, kAudioTag, "audio file not found: %s",
                        file_name.c_str());
    return;
  }

  std::shared_ptr<rlvm_android::GameFileSystem> files =
      rlvm_android::GetGameFileSystem();
  if (!files) return;

  rlvm_android::AudioEngine& audio = rlvm_android::AudioEngine::Instance();
  if (!audio.Start()) {
    __android_log_print(ANDROID_LOG_ERROR, kAudioTag, "audio start failed: %s",
                        audio.LastError().c_str());
    return;
  }

  const int fd = files->OpenFd(file_id.string());
  if (fd < 0) return;

  // OpenSource 接管 fd 的所有权（fdopen），失败时由它负责关闭。
  std::unique_ptr<rlvm_android::AudioSource> source =
      audio.OpenSource(fd, ExtensionOf(file_id.string()));
  if (!source) {
    __android_log_print(ANDROID_LOG_WARN, kAudioTag, "audio decode failed: %s",
                        file_id.string().c_str());
    return;
  }

  __android_log_print(ANDROID_LOG_INFO, kAudioTag,
                      "play channel=%d file=%s loop=%d volume=%d", engine_channel,
                      file_id.string().c_str(), loop ? 1 : 0, volume);
  audio.Play(engine_channel, std::move(source), loop,
             std::max(0, std::min(255, volume)));
}

// -- BGM --------------------------------------------------------------------

int AndroidSoundSystem::BgmStatus() const {
  return rlvm_android::AudioEngine::Instance().IsPlaying(kBgmEngineChannel) ? 1 : 0;
}

void AndroidSoundSystem::BgmPlay(const std::string& bgm_name, bool loop) {
  BgmPlay(bgm_name, loop, 0, 0);
}

void AndroidSoundSystem::BgmPlay(const std::string& bgm_name,
                                 bool loop,
                                 int fade_in_ms) {
  BgmPlay(bgm_name, loop, fade_in_ms, 0);
}

void AndroidSoundSystem::BgmPlay(const std::string& bgm_name,
                                 bool loop,
                                 int fade_in_ms,
                                 int /*fade_out_ms*/) {
  rlvm_android::AudioEngine& audio = rlvm_android::AudioEngine::Instance();
  audio.Stop(kBgmEngineChannel);

  bgm_name_ = bgm_name;
  bgm_looping_ = loop;
  bgm_paused_ = false;

  // 淡入：先以 0 音量开始，再渐变到目标音量。
  PlayOnChannel(kBgmEngineChannel, bgm_name, loop,
                fade_in_ms > 0 ? 0 : CurrentBgmVolume());
  if (fade_in_ms > 0) {
    audio.FadeVolume(kBgmEngineChannel, CurrentBgmVolume(), fade_in_ms);
  }
}

void AndroidSoundSystem::BgmStop() {
  rlvm_android::AudioEngine::Instance().Stop(kBgmEngineChannel);
  bgm_name_.clear();
  bgm_looping_ = false;
  bgm_paused_ = false;
}

void AndroidSoundSystem::BgmPause() {
  // 引擎没有真正的暂停：把音量降到 0。流继续解码，所以恢复是无缝的。
  rlvm_android::AudioEngine::Instance().SetVolume(kBgmEngineChannel, 0);
  bgm_paused_ = true;
}

void AndroidSoundSystem::BgmUnPause() {
  if (!bgm_paused_) return;
  rlvm_android::AudioEngine::Instance().SetVolume(kBgmEngineChannel,
                                                  CurrentBgmVolume());
  bgm_paused_ = false;
}

void AndroidSoundSystem::BgmFadeOut(int fade_out_ms) {
  // 语义对齐 SDL 端：`Mix_FadeOutMusic` 是"淡出**并停**"，不是只把音量拉到 0。
  // RLVM 的 `bgmFadeOutEx`(op<1:20:106,1>) 会推 WaitLongOperation 等
  // `BgmStatus()==0`（= 本引擎 IsPlaying）。以前只做音量淡出，通道一直算在播，
  // 那个等永远不返回 —— 相册 Scene 回想点进去必卡死就是这个。
  rlvm_android::AudioEngine::Instance().FadeOutAndStop(kBgmEngineChannel,
                                                       fade_out_ms);
}

std::string AndroidSoundSystem::GetBgmName() const { return bgm_name_; }

bool AndroidSoundSystem::BgmLooping() const { return bgm_looping_; }

void AndroidSoundSystem::SetBgmVolumeScript(const int level, const int fade_in_ms) {
  SoundSystem::SetBgmVolumeScript(level, fade_in_ms);
  rlvm_android::AudioEngine::Instance().FadeVolume(kBgmEngineChannel,
                                                   CurrentBgmVolume(), fade_in_ms);
}

void AndroidSoundSystem::SetBgmVolumeMod(const int in) {
  SoundSystem::SetBgmVolumeMod(in);
  ApplyChannelVolume(kBgmEngineChannel);
}

// -- WAV / SE ---------------------------------------------------------------

void AndroidSoundSystem::WavPlay(const std::string& wav_file, bool loop) {
  WavPlay(wav_file, loop, 0, 0);
}

void AndroidSoundSystem::WavPlay(const std::string& wav_file,
                                 bool loop,
                                 const int channel) {
  WavPlay(wav_file, loop, channel, 0);
}

void AndroidSoundSystem::WavPlay(const std::string& wav_file,
                                 bool loop,
                                 const int channel,
                                 const int fadein_ms) {
  if (channel < 0 || channel >= KOE_CHANNEL) return;
  const int volume = compute_channel_volume(GetChannelVolume(channel),
                                            pcm_volume_mod());
  PlayOnChannel(channel, wav_file, loop, fadein_ms > 0 ? 0 : volume);
  if (fadein_ms > 0) {
    rlvm_android::AudioEngine::Instance().FadeVolume(channel, volume, fadein_ms);
  }
}

bool AndroidSoundSystem::WavPlaying(const int channel) {
  return rlvm_android::AudioEngine::Instance().IsPlaying(channel);
}

void AndroidSoundSystem::WavStop(const int channel) {
  rlvm_android::AudioEngine::Instance().Stop(channel);
}

void AndroidSoundSystem::WavStopAll() {
  for (int channel = 0; channel < KOE_CHANNEL; ++channel) {
    rlvm_android::AudioEngine::Instance().Stop(channel);
  }
}

void AndroidSoundSystem::WavFadeOut(const int channel, const int fadetime) {
  rlvm_android::AudioEngine::Instance().FadeVolume(channel, 0, fadetime);
}

void AndroidSoundSystem::PlaySe(const int se_num) {
  SeTable::const_iterator entry = se_table().find(se_num);
  if (entry == se_table().end()) return;
  const int channel = entry->second.second;
  if (channel < 0 || channel >= KOE_CHANNEL) return;
  PlayOnChannel(channel, entry->second.first, false,
                compute_channel_volume(GetChannelVolume(channel), se_volume_mod()));
}

bool AndroidSoundSystem::HasSe(const int se_num) {
  return se_table().find(se_num) != se_table().end();
}

void AndroidSoundSystem::SetChannelVolume(const int channel, const int level) {
  SoundSystem::SetChannelVolume(channel, level);
  ApplyChannelVolume(channel);
}

void AndroidSoundSystem::SetPcmVolumeMod(const int in) {
  SoundSystem::SetPcmVolumeMod(in);
  for (int channel = 0; channel < KOE_CHANNEL; ++channel) ApplyChannelVolume(channel);
}

void AndroidSoundSystem::SetSeVolumeMod(const int in) {
  SoundSystem::SetSeVolumeMod(in);
}

// -- 语音（KOE）-------------------------------------------------------------
//
// 上游把"找到语音样本 + 解码"放在 voice_cache_ 与各个 VoiceArchive（KOE/NWK/OVK）
// 里，平台侧只负责把解出来的 PCM 播出来。SDL 后端用 Mix_Chunk 播；我们则把
// Decode() 返回的内存 WAV 交给 AudioEngine 的 KOE 通道。

bool AndroidSoundSystem::KoePlaying() const {
  return rlvm_android::AudioEngine::Instance().IsPlaying(KOE_CHANNEL);
}

void AndroidSoundSystem::KoeStop() {
  rlvm_android::AudioEngine::Instance().Stop(KOE_CHANNEL);
}

void AndroidSoundSystem::KoePlayImpl(int id) {
  // 进门先记一条：用来区分"游戏根本没请求语音"与"请求了但被开关/查找拦下"。
  __android_log_print(ANDROID_LOG_INFO, kAudioTag,
                      "koe: request id=%d enabled=%d playing=%d", id,
                      is_koe_enabled(), KoePlaying() ? 1 : 0);
  if (!is_koe_enabled()) return;

  std::shared_ptr<VoiceSample> sample = voice_cache_.Find(id);
  if (!sample) {
    // 上游这里会抛 std::runtime_error；若照抛，异常会在指令层被吞掉，
    // 表现为"语音莫名其妙没有"，很难排查。这里明确记一条。
    __android_log_print(ANDROID_LOG_WARN, kAudioTag, "koe: no sample for id=%d", id);
    return;
  }

  int length = 0;
  char* data = nullptr;
  try {
    data = sample->Decode(&length);
  } catch (const std::exception& e) {
    __android_log_print(ANDROID_LOG_WARN, kAudioTag, "koe: decode failed id=%d: %s",
                        id, e.what());
    return;
  }
  if (data == nullptr || length <= 0) {
    delete[] data;
    return;
  }

  rlvm_android::AudioEngine& audio = rlvm_android::AudioEngine::Instance();
  if (!audio.Start()) {
    __android_log_print(ANDROID_LOG_ERROR, kAudioTag, "audio start failed: %s",
                        audio.LastError().c_str());
    delete[] data;
    return;
  }

  // OpenMemoryWavSource 内部会复制一份，所以原始缓冲可以立刻释放
  //（Decode() 返回的是 new char[]，见 ovk_voice_sample.cc）。
  std::unique_ptr<rlvm_android::AudioSource> source =
      rlvm_android::OpenMemoryWavSource(data, static_cast<size_t>(length));
  delete[] data;
  if (!source) {
    __android_log_print(ANDROID_LOG_WARN, kAudioTag, "koe: source build failed id=%d",
                        id);
    return;
  }

  // 音量与 SDL 后端一致：语音通道用 KoeVolume_mod。
  const int volume =
      compute_channel_volume(GetChannelVolume(KOE_CHANNEL), GetKoeVolume_mod());
  __android_log_print(ANDROID_LOG_INFO, kAudioTag, "koe: play id=%d volume=%d", id,
                      volume);
  audio.Play(KOE_CHANNEL, std::move(source), false,
             std::max(0, std::min(255, volume)));
}

// ---------------------------------------------------------------------------
// AndroidSystem
// ---------------------------------------------------------------------------

AndroidSystem::AndroidSystem(Gameexe& gameexe)
    : gameexe_(gameexe),
      graphics_(new AndroidGraphicsSystem(*this, gameexe)),
      event_system_(new AndroidEventSystem(gameexe)),
      text_system_(new AndroidTextSystem(*this, gameexe)),
      sound_system_(new AndroidSoundSystem(*this)) {}

AndroidSystem::~AndroidSystem() {
  // 也覆盖异常和提前返回。影片生产者退出后才能销毁混音通道。
  rlvm_android::MovPlayer::Instance().Stop();
  rlvm_android::AudioEngine::Instance().Shutdown();
}

// 合成一帧并按上游约定清脏标记。抽成函数是为了让"合帧时机"可切：
// 现行为在脚本之后调用，`refresh_before_run=1` 时改为脚本之前调用（上游次序）。
static void RefreshAndClearDirty(AndroidGraphicsSystem& g) {
  // Effect 在长操作里自行 BeginFrame/EndFrame。此时普通合成会覆盖转场，
  // 也不能清除转场结束后需要处理的脏标记。
  if (!g.is_responsible_for_update()) return;
  // 诊断：小游戏里「脚本 ~16 帧/秒、画面却只有 ~1 帧/秒」，先量清这 1 秒花在哪。
  const auto t0 = std::chrono::steady_clock::now();
  g.Refresh(nullptr);
  g.OnScreenRefreshed();  // 上游在 Refresh 之后清脏标记
  const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  static int n = 0;
  static long long acc = 0;
  static int slow = 0;
  ++n;
  acc += us;
  if (us > 50000) ++slow;   // 超过 50ms 记一次「慢帧」
  if (n % 120 == 0) {
    __android_log_print(ANDROID_LOG_INFO, "rlvm-graphics",
                        "refresh: n=%d avg=%.1fms slow(>50ms)=%d last=%.1fms",
                        n, (double)acc / n / 1000.0, slow, (double)us / 1000.0);
    n = 0;
    acc = 0;
    slow = 0;
  }
}

void AndroidSystem::Run(RLMachine& machine) {
  // 与上游 SDLSystem::Run 相同的顺序：事件 -> 文本 -> 声音 -> 图形 -> 平台。
  event_system_->ExecuteEventSystem(machine);
  text_system_->ExecuteTextSystem();
  sound_system_->ExecuteSoundSystem();
  graphics_->ExecuteGraphicsSystem(machine);

  // 诊断 refresh_before_run=1：按**上游次序**在跑脚本之前合成。
  // 这样合成到的永远是"上一遍完整搭好"的对象状态，不会撞上脚本里
  // 「objChildFgInit 重置 → 重新建对象」之间的中间态（见 android_system.h）。
  if (IsRefreshBeforeRun()) RefreshAndClearDirty(*graphics_);

  if (platform())
    platform()->Run(machine);

  // **上游只在 WaitLongOperation 里把 object_state_dirty_ 转成「屏幕脏」**
  // （见 long_operations/wait_long_operation.cc:127）。小游戏/实时动画的帧循环并不是
  // 每帧都进 wait（脚本自己转圈 + objbtn_select 改成非阻塞之后更明显），
  // 于是 obj* 指令改了对象、却没有任何人把屏幕标脏 -> 合成器不重绘 ->
  // **画面冻住、脚本和 DLL 却一直在跑**（真机现象：间隔 4 秒的两张截图 MD5 完全相同）。
  // 这里补一次同样的转换。
  if (graphics_->object_state_dirty()) {
    graphics_->MarkScreenAsDirty(GUT_DISPLAY_OBJ);
  }

  // 上游由 SDL 的视频事件驱动重绘；Android 侧没有这种事件源，
  // 因此合帧由主循环触发——但**必须与上游一样只在脏标记置位时合成**（D-022）：
  // 上游 SDLGraphicsSystem::ExecuteGraphicsSystem 里是
  //   `if (is_responsible_for_update() && screen_needs_refresh()) { Refresh(); OnScreenRefreshed(); }`
  // 只有屏幕被标记为脏才做一次全屏 CPU 合成，合完清标记。
  //
  // 此前我们每轮无条件 Refresh()：全屏背景 + 所有对象 + 文字每轮重合成一遍，
  // 白吃主循环时间；而 RealLive 有大量"每帧推进一步"的动画（对象位移、闪烁、菜单
  // 光标、场景过渡…），主循环被拖慢的观感就是"动画渲染很慢"。
  //
  // 设备侧诊断文件写 dirty_gate=0 可以退回旧行为做对比。
  if (!IsRefreshBeforeRun() &&
      (event_system_->OpeningActive() || !IsDirtyGateEnabled() ||
       graphics_->screen_needs_refresh() ||
       graphics_->notices_muted() != rlvm_android::LbMuteEveDisplayWanted())) {
    RefreshAndClearDirty(*graphics_);
  }
}

GraphicsSystem& AndroidSystem::graphics() { return *graphics_; }
EventSystem& AndroidSystem::event() { return *event_system_; }
Gameexe& AndroidSystem::gameexe() { return gameexe_; }
TextSystem& AndroidSystem::text() { return *text_system_; }
SoundSystem& AndroidSystem::sound() { return *sound_system_; }
