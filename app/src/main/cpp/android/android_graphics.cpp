#include "android/android_graphics.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include <android/bitmap.h>
#include <android/imagedecoder.h>
#include <android/log.h>
#include <unistd.h>

#include "android/game_file_system.h"
#include "android/mov_player.h"
#include "android/mirrored_object.h"
#include "android/pixel_alpha.h"
#include "android/app_log.h"
#include "android/pt_ui_asset.h"
#include "android/font_engine.h"
#include "systems/base/colour.h"
#include "systems/base/graphics_object.h"
#include "systems/base/system.h"
#include "systems/base/system_error.h"
#include "utilities/exception.h"
#include "utilities/graphics.h"
#include "xclannad/file.h"

namespace {

// 合成统计：见头文件里的说明。引擎线程写、探针线程读，用互斥锁即可。
std::mutex g_blit_stats_mutex;
GraphicsBlitStats g_blit_stats;
// 统计默认关闭：它是逐像素累加，放在渲染热路径里纯属浪费。
// 需要时用诊断文件里的 blit_stats=1 打开。
bool g_blit_stats_enabled = false;

// D-022 的 blit 优化开关（诊断用）：false = 退回保守路径（不裁剪、不走 memcpy）。
bool g_blit_fast_enabled = true;

// 「谁把屏幕标脏」的统计（诊断用）：见头文件 SetDirtyStatsEnabled 的说明。
bool g_dirty_stats_enabled = false;
uint64_t g_dirty_counts[5] = {0, 0, 0, 0, 0};

// 合成成本探针（D-022）：每秒统计 blit 调用数、写入像素数、累计耗时。
// 两次 NowMicros() 的开销相对一次 blit 可以忽略，因此常开、不设开关。
uint64_t g_blit_time_us = 0;
uint64_t g_blit_pixels = 0;
uint64_t g_blit_calls = 0;
uint64_t g_blit_worst_us = 0;
// 合成路径计数（见 BlitToSurface）：fast = 整行 memcpy，slow = 逐像素处理。
uint64_t g_blit_fast_calls = 0;
uint64_t g_blit_slow_calls = 0;
std::string g_blit_worst_desc;

uint64_t NowMicros() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

constexpr char kGraphicsLogTag[] = "rlvm-graphics";
inline uint32_t PackRGBA(int r, int g, int b, int a) {
  return static_cast<uint32_t>(r & 0xFF) | (static_cast<uint32_t>(g & 0xFF) << 8) |
         (static_cast<uint32_t>(b & 0xFF) << 16) |
         (static_cast<uint32_t>(a & 0xFF) << 24);
}

inline int RedOf(uint32_t p) { return static_cast<int>(p & 0xFF); }
inline int GreenOf(uint32_t p) { return static_cast<int>((p >> 8) & 0xFF); }
inline int BlueOf(uint32_t p) { return static_cast<int>((p >> 16) & 0xFF); }
inline int AlphaOf(uint32_t p) { return static_cast<int>((p >> 24) & 0xFF); }

inline int Clamp255(int v) { return std::max(0, std::min(255, v)); }

// 在 |area| 与 |bounds| 的交集上迭代，避免每个调用点重复裁剪。
template <typename Fn>
void ForEachPixel(const Rect& area, const Size& bounds, Fn fn) {
  const int x0 = std::max(0, area.x());
  const int y0 = std::max(0, area.y());
  const int x1 = std::min(bounds.width(), area.x() + area.width());
  const int y1 = std::min(bounds.height(), area.y() + area.height());
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      fn(x, y);
    }
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// AndroidSurface
// ---------------------------------------------------------------------------

AndroidSurface::AndroidSurface(const Size& size, AndroidGraphicsSystem* owner)
    : owner_(owner) {
  Resize(size);
}

void AndroidSurface::Resize(const Size& size) {
  size_ = size;
  const size_t count =
      static_cast<size_t>(std::max(0, size.width())) *
      static_cast<size_t>(std::max(0, size.height()));
  pixels_.assign(count, 0u);
  // 新分配的表面全是透明像素；包围盒留空，等第一次真正画东西时再扩展。
  ResetContentBoundsToEmpty();
  pixels_opaque_ = false;

  // 不变式：区域表永远非空——GetPattern 返回引用，空表会越界。
  // 没有显式设置过区域表的表面（DC0/DC1、临时表面）默认「整张图算一个子图」，
  // 尺寸变化时跟着更新。
  if (!region_table_explicit_) {
    GrpRect whole;
    whole.rect = Rect(Point(0, 0), size);
    whole.originX = 0;
    whole.originY = 0;
    region_table_.assign(1, whole);
  }
}

void AndroidSurface::SetRegionTable(std::vector<GrpRect> region_table) {
  region_table_explicit_ = true;
  if (region_table.empty()) {
    GrpRect whole;
    whole.rect = Rect(Point(0, 0), size_);
    whole.originX = 0;
    whole.originY = 0;
    region_table_.assign(1, whole);
    return;
  }
  region_table_ = std::move(region_table);
}

int AndroidSurface::GetNumPatterns() const {
  return static_cast<int>(region_table_.size());
}

// 与上游 SDLSurface 一致：越界的子图编号退回第 0 个
//（RealLive 脚本里常见「文件只有一个子图，但 pattern 号照样给」的写法）。
const Surface::GrpRect& AndroidSurface::GetPattern(int patt_no) const {
  if (patt_no >= 0 && static_cast<size_t>(patt_no) < region_table_.size()) {
    return region_table_[static_cast<size_t>(patt_no)];
  }
  return region_table_[0];
}

bool AndroidSurface::Contains(int x, int y) const {
  return x >= 0 && y >= 0 && x < size_.width() && y < size_.height();
}

std::shared_ptr<AndroidSurface> AndroidSurface::DecodePng(
    const std::vector<char>& data, AndroidGraphicsSystem* owner) {
  AImageDecoder* raw = nullptr;
  if (AImageDecoder_createFromBuffer(data.data(), data.size(), &raw) !=
      ANDROID_IMAGE_DECODER_SUCCESS)
    throw SystemError("Cannot open PNG image");
  std::unique_ptr<AImageDecoder, decltype(&AImageDecoder_delete)> decoder(
      raw, AImageDecoder_delete);
  const auto* header = AImageDecoder_getHeaderInfo(raw);
  const int width = AImageDecoderHeaderInfo_getWidth(header);
  const int height = AImageDecoderHeaderInfo_getHeight(header);
  // Bound the decoded allocation on both 32-bit and 64-bit builds.
  if (width <= 0 || height <= 0 || int64_t(width) * height > 32 * 1024 * 1024)
    throw SystemError("Invalid or oversized PNG image");
  if (AImageDecoder_setAndroidBitmapFormat(raw, ANDROID_BITMAP_FORMAT_RGBA_8888) !=
          ANDROID_IMAGE_DECODER_SUCCESS ||
      AImageDecoder_setUnpremultipliedRequired(raw, true) !=
          ANDROID_IMAGE_DECODER_SUCCESS)
    throw SystemError("Cannot configure straight RGBA for PNG");
  auto surface = std::make_shared<AndroidSurface>(Size(width, height), owner);
  if (AImageDecoder_decodeImage(raw, surface->pixels_.data(),
                                size_t(width) * sizeof(uint32_t),
                                surface->pixels_.size() * sizeof(uint32_t)) !=
      ANDROID_IMAGE_DECODER_SUCCESS)
    throw SystemError("Cannot decode PNG image");
  surface->ComputeExactContentBounds();
  surface->SetIsMask(!surface->pixels_opaque());
  surface->SetRegionTable({});
  return surface;
}

void AndroidSurface::SetPixelsFromRGBA(const void* rgba) {
  const size_t bytes = pixels_.size() * sizeof(uint32_t);
  if (rgba == nullptr || bytes == 0) return;
  std::memcpy(pixels_.data(), rgba, bytes);
  ComputeExactContentBounds();
}

void AndroidSurface::BlendCoverage(const uint8_t* coverage,
                                   int width,
                                   int height,
                                   int x,
                                   int y,
                                   const RGBColour& colour) {
  if (coverage == nullptr || width <= 0 || height <= 0) return;

  for (int row = 0; row < height; ++row) {
    const int py = y + row;
    if (py < 0 || py >= size_.height()) continue;
    for (int column = 0; column < width; ++column) {
      const int px = x + column;
      if (px < 0 || px >= size_.width()) continue;

      const int alpha = coverage[static_cast<size_t>(row) * width + column];
      if (alpha == 0) continue;

      uint32_t& pixel = pixels_[static_cast<size_t>(py) * size_.width() + px];
      pixel = rlvm_android::SourceOver(
          PackRGBA(colour.r(), colour.g(), colour.b(), 255), pixel, alpha);
    }
  }
  // 字形落在 (x, y, width, height) 内：用这个矩形扩展包围盒（保守但足够紧）。
  ExtendContentBounds(x, y, width, height);
  // 覆盖度混合只会让 alpha 增大：原本整面 255 的面
  // 混合后仍是整面 255，所以这里不必失效。
}

Size AndroidSurface::GetSize() const { return size_; }

void AndroidSurface::Fill(const RGBAColour& colour) {
  Fill(colour, Rect(Point(0, 0), size_));
}

void AndroidSurface::Fill(const RGBAColour& colour, const Rect& area) {
  const uint32_t packed =
      PackRGBA(colour.r(), colour.g(), colour.b(), colour.a());
  // 整屏清零（透明）→ 包围盒清空；否则把填充区域并入包围盒。
  const bool whole_surface =
      area.x() <= 0 && area.y() <= 0 && area.width() >= size_.width() &&
      area.height() >= size_.height();
  if (whole_surface) {
    // 整屏填充是热路径（每帧清屏）：一次性 fill 比逐像素 lambda 快得多。
    std::fill(pixels_.begin(), pixels_.end(), packed);
  } else {
    ForEachPixel(area, size_, [&](int x, int y) {
      pixels_[static_cast<size_t>(y) * size_.width() + x] = packed;
    });
  }
  // 整面不透明标志：只有「覆盖全屏且 alpha=255」才能置位，其余一律保守失效。
  //   · 写入的像素带透明（a<255）→ 整面不再保证全不透明；
  //   · 覆盖全屏且 a=255 → 整面全不透明；
  //   · 部分区域且 a=255 → 不建立也不破坏（保持原状态）。
  if (colour.a() != 255) {
    pixels_opaque_ = false;
  } else if (whole_surface) {
    pixels_opaque_ = true;
  }
  if (colour.a() == 0) {
    if (whole_surface) ResetContentBoundsToEmpty();
  } else {
    ExtendContentBounds(area.x(), area.y(), area.width(), area.height());
  }
}

void AndroidSurface::ToneCurve(const ToneCurveRGBMap effect, const Rect& area) {
  ForEachPixel(area, size_, [&](int x, int y) {
    uint32_t& p = pixels_[static_cast<size_t>(y) * size_.width() + x];
    const int a = AlphaOf(p);
    p = PackRGBA(effect[0][RedOf(p)], effect[1][GreenOf(p)], effect[2][BlueOf(p)],
                 a);
  });
}

void AndroidSurface::Invert(const Rect& area) {
  ForEachPixel(area, size_, [&](int x, int y) {
    uint32_t& p = pixels_[static_cast<size_t>(y) * size_.width() + x];
    p = PackRGBA(255 - RedOf(p), 255 - GreenOf(p), 255 - BlueOf(p), AlphaOf(p));
  });
}

void AndroidSurface::Mono(const Rect& area) {
  ForEachPixel(area, size_, [&](int x, int y) {
    uint32_t& p = pixels_[static_cast<size_t>(y) * size_.width() + x];
    const int grey = (RedOf(p) * 299 + GreenOf(p) * 587 + BlueOf(p) * 114) / 1000;
    p = PackRGBA(grey, grey, grey, AlphaOf(p));
  });
}

void AndroidSurface::ApplyColour(const RGBColour& colour, const Rect& area) {
  ForEachPixel(area, size_, [&](int x, int y) {
    uint32_t& p = pixels_[static_cast<size_t>(y) * size_.width() + x];
    p = PackRGBA(RedOf(p) * colour.r() / 255, GreenOf(p) * colour.g() / 255,
                 BlueOf(p) * colour.b() / 255, AlphaOf(p));
  });
}

/**
 * 精确重算内容包围盒（alpha != 0 的最小外接矩形），顺带算出「整面是否全不透明」。
 *
 * 两件事共享同一次全图扫描：图片加载本来就要扫一遍求包围盒，这里再多比较一次
 * alpha 是否为 255，几乎不增加成本，却让后续每帧合成能走 memcpy 快路径。
 */
void AndroidSurface::ComputeExactContentBounds() {
  const int w = size_.width();
  const int h = size_.height();
  if (w <= 0 || h <= 0) {
    ResetContentBoundsToEmpty();
    pixels_opaque_ = false;
    return;
  }
  int x0 = w, y0 = h, x1 = 0, y1 = 0;
  bool all_opaque = true;
  for (int y = 0; y < h; ++y) {
    const uint32_t* row = pixels_.data() + static_cast<size_t>(y) * w;
    for (int x = 0; x < w; ++x) {
      const int alpha = static_cast<int>(row[x] >> 24);
      if (alpha != 255) all_opaque = false;
      if (alpha == 0) continue;  // 全透明像素不算内容
      if (x < x0) x0 = x;
      if (x >= x1) x1 = x + 1;
      if (y < y0) y0 = y;
      if (y >= y1) y1 = y + 1;
    }
  }
  pixels_opaque_ = all_opaque;
  if (x0 >= x1 || y0 >= y1) {
    ResetContentBoundsToEmpty();
    return;
  }
  content_x0_ = x0;
  content_y0_ = y0;
  content_x1_ = x1;
  content_y1_ = y1;
}

/** 把矩形并入内容包围盒（保守超集）。 */
void AndroidSurface::ExtendContentBounds(int x, int y, int width, int height) {
  if (width <= 0 || height <= 0) return;
  const int x1 = x + width;
  const int y1 = y + height;
  if (content_x0_ >= content_x1_ || content_y0_ >= content_y1_) {
    content_x0_ = x;
    content_y0_ = y;
    content_x1_ = x1;
    content_y1_ = y1;
    return;
  }
  content_x0_ = std::min(content_x0_, x);
  content_y0_ = std::min(content_y0_, y);
  content_x1_ = std::max(content_x1_, x1);
  content_y1_ = std::max(content_y1_, y1);
}

void AndroidSurface::BlitToSurface(Surface& dest_surface,
                                   const Rect& src,
                                   const Rect& dst,
                                   int alpha,
                                   bool use_src_alpha) const {
  AndroidSurface* dest = dynamic_cast<AndroidSurface*>(&dest_surface);
  if (dest == nullptr || alpha <= 0) return;

  // 源包围盒裁剪（见头文件里的说明）：整屏大小但内容只占一角的图层，其全透明边角
  // 不必逐像素扫过。实测这一条把一次合成从 ~7ms 降到亚毫秒级。
  Rect src_rect = src;
  Rect dst_rect = dst;
  if (g_blit_fast_enabled && use_src_alpha && content_x0_ < content_x1_ &&
      content_y0_ < content_y1_) {
    const int nx0 = std::max(src.x(), content_x0_);
    const int ny0 = std::max(src.y(), content_y0_);
    const int nx1 = std::min(src.x() + src.width(), content_x1_);
    const int ny1 = std::min(src.y() + src.height(), content_y1_);
    if (nx1 <= nx0 || ny1 <= ny0) return;  // 与内容不相交：整块跳过
    dst_rect = Rect(Point(dst.x() + (nx0 - src.x()), dst.y() + (ny0 - src.y())),
                    Size(nx1 - nx0, ny1 - ny0));
    src_rect = Rect(Point(nx0, ny0), Size(nx1 - nx0, ny1 - ny0));
  }
  // 目标侧的内容包围盒同步扩展（保守超集，只会偏大）。
  dest->ExtendContentBounds(dst_rect.x(), dst_rect.y(), dst_rect.width(),
                            dst_rect.height());

  uint64_t written = 0;
  uint64_t nonblack = 0;

  const Size dst_size = dest->GetSize();
  const int copy_w = std::min(src_rect.width(), dst_rect.width());
  const int copy_h = std::min(src_rect.height(), dst_rect.height());
  const int base_alpha = Clamp255(alpha);

  // 统计只在显式打开时累加（逐像素两个计数器在热路径里很贵）。
  const bool raw_copy = !use_src_alpha && base_alpha == 255;
  const bool stats = g_blit_stats_enabled;

  const int src_width = size_.width();
  const int dst_width = dst_size.width();

  const uint64_t blit_start_us = NowMicros();
  ++g_blit_calls;
  // 路径计数（诊断）：快路径 = 整行 memcpy；慢路径 = 逐像素 alpha 处理。
  // 专门用来回答「明明是背景/立绘，为什么还这么慢」——即快路径到底有没有命中。
  if (base_alpha == 255 && (!use_src_alpha || pixels_opaque_)) {
    ++g_blit_fast_calls;
  } else {
    ++g_blit_slow_calls;
  }
  // 像素计数走局部累加：热循环里每像素对全局变量做一次读改写会明显拖慢。
  uint64_t local_pixels = 0;

  // 行范围也要收紧到两个表面之内：源/目标矩形可能带超出表面的偏移或尺寸
  //（实测有一次合成里 9 次 blit 只写 6.5K 像素，却要 ~7ms——就是这种空跑几万行）。
  // 这里只影响"跑多少行"，越界行本来就在下面 continue 掉，输出逐像素不变。
  int y_begin = std::max(0, -src_rect.y());
  y_begin = std::max(y_begin, -dst_rect.y());
  int y_end = std::min(copy_h, size_.height() - src_rect.y());
  y_end = std::min(y_end, dst_size.height() - dst_rect.y());

  for (int y = y_begin; y < y_end; ++y) {
    const int sy = src_rect.y() + y;
    const int dy = dst_rect.y() + y;
    if (sy < 0 || sy >= size_.height() || dy < 0 || dy >= dst_size.height()) continue;

    // 把这一行的有效 x 区间一次算好，内层循环里就没有任何边界判断。
    int x_begin = std::max(0, -src_rect.x());
    x_begin = std::max(x_begin, -dst_rect.x());
    int x_end = std::min(copy_w, src_width - src_rect.x());
    x_end = std::min(x_end, dst_width - dst_rect.x());
    if (x_begin >= x_end) continue;

    const uint32_t* s_row =
        pixels_.data() + static_cast<size_t>(sy) * src_width + src_rect.x();
    uint32_t* d_row =
        dest->pixels_.data() + static_cast<size_t>(dy) * dst_width + dst_rect.x();

    // 整行都不透明时直接整段拷贝：这是背景层与全屏推屏最常见的情形。
    // 源面已确认整面 alpha 全 255 时同样成立——原逐像素路径此时走的也是 d = s。
    if (raw_copy || (g_blit_fast_enabled && base_alpha == 255 && pixels_opaque_)) {
      const size_t count = static_cast<size_t>(x_end - x_begin);
      std::memmove(d_row + x_begin, s_row + x_begin, count * sizeof(uint32_t));
      local_pixels += count;
      if (stats) {
        written += count;
        for (int x = x_begin; x < x_end; ++x) {
          if ((d_row[x] & 0x00FFFFFFu) != 0) ++nonblack;
        }
      }
      continue;
    }

    // base_alpha == 255 时 eff_a 恒等于 src_a，省掉每像素一次乘除——这是
    // 「源面没被判定为整面不透明、又确实需要混合」时最快的补救路径。
    if (base_alpha == 255) {
      for (int x = x_begin; x < x_end; ++x) {
        const uint32_t s = s_row[x];
        const int src_a = AlphaOf(s);
        if (src_a == 0) continue;

        uint32_t& d = d_row[x];
        if (src_a == 255) {
          d = s;
          ++local_pixels;
          if (stats) {
            ++written;
            if ((d & 0x00FFFFFFu) != 0) ++nonblack;
          }
          continue;
        }
        d = rlvm_android::SourceOver(s, d, src_a);
        ++local_pixels;
        if (stats) {
          ++written;
          if ((d & 0x00FFFFFFu) != 0) ++nonblack;
        }
      }
      continue;
    }

    for (int x = x_begin; x < x_end; ++x) {
      const uint32_t s = s_row[x];
      const int src_a = use_src_alpha ? AlphaOf(s) : 255;
      const int eff_a = src_a * base_alpha / 255;
      if (eff_a == 0) continue;

      uint32_t& d = d_row[x];
      if (eff_a == 255) {
        d = s;
        ++local_pixels;
        if (stats) {
          ++written;
          if ((d & 0x00FFFFFFu) != 0) ++nonblack;
        }
        continue;
      }
      d = rlvm_android::SourceOver(s, d, eff_a);
      ++local_pixels;
      if (stats) {
        ++written;
        if ((d & 0x00FFFFFFu) != 0) ++nonblack;
      }
    }
  }
  g_blit_pixels += local_pixels;

  dest->SetOpaque(rlvm_android::OpaqueAfterBlit(
      dest->pixels_opaque(), pixels_opaque_, raw_copy, base_alpha == 255,
      local_pixels == dest->pixels_.size()));

  const uint64_t call_us = NowMicros() - blit_start_us;
  g_blit_time_us += call_us;
  // 记录最慢的一次调用（连同它的矩形），用于定位"空跑"的来源。
  if (call_us > g_blit_worst_us) {
    g_blit_worst_us = call_us;
    g_blit_worst_desc =
        std::to_string(src_rect.x()) + "," + std::to_string(src_rect.y()) + " " +
        std::to_string(src_rect.width()) + "x" + std::to_string(src_rect.height()) +
        " -> " + std::to_string(dst_rect.x()) + "," + std::to_string(dst_rect.y()) +
        " src_surface=" + std::to_string(src_width) + "x" +
        std::to_string(size_.height());
  }
  if (!stats) return;
  std::lock_guard<std::mutex> lock(g_blit_stats_mutex);
  ++g_blit_stats.calls;
  g_blit_stats.written_pixels += written;
  g_blit_stats.nonblack_pixels += nonblack;
}

GraphicsBlitStats TakeGraphicsBlitStats() {
  std::lock_guard<std::mutex> lock(g_blit_stats_mutex);
  GraphicsBlitStats stats = g_blit_stats;
  g_blit_stats = GraphicsBlitStats();
  return stats;
}

void SetBlitStatsEnabled(bool enabled) { g_blit_stats_enabled = enabled; }

void SetBlitFastEnabled(bool enabled) { g_blit_fast_enabled = enabled; }

void SetDirtyStatsEnabled(bool enabled) { g_dirty_stats_enabled = enabled; }

std::string TakeDirtyStatsSummary() {
  static const char* kNames[5] = {"dc0", "hik", "obj", "text", "mouse"};
  std::string out;
  for (int i = 0; i < 5; ++i) {
    if (!out.empty()) out += ' ';
    out += kNames[i];
    out += '=';
    out += std::to_string(g_dirty_counts[i]);
    g_dirty_counts[i] = 0;
  }
  return out;
}

std::string TakeBlitWorstSummary(uint64_t& worst_us) {
  worst_us = g_blit_worst_us;
  std::string desc = g_blit_worst_desc;
  g_blit_worst_us = 0;
  g_blit_worst_desc.clear();
  return desc;
}

void TakeBlitCostSummary(uint64_t& calls, uint64_t& pixels, uint64_t& time_us) {
  calls = g_blit_calls;
  pixels = g_blit_pixels;
  time_us = g_blit_time_us;
  g_blit_calls = 0;
  g_blit_pixels = 0;
  g_blit_time_us = 0;
}

/** 合成路径计数（fast=整行 memcpy / slow=逐像素）；读取即清零。 */
void TakeBlitPathSummary(uint64_t& fast_calls, uint64_t& slow_calls) {
  fast_calls = g_blit_fast_calls;
  slow_calls = g_blit_slow_calls;
  g_blit_fast_calls = 0;
  g_blit_slow_calls = 0;
}

// 「推屏」在 CPU 合成架构下等价于「合成到帧缓冲」：上游 SDL 后端把这些调用送进
// GL 管线，我们则落到 AndroidGraphicsSystem::frame_buffer() 上，
// 最后由 GL 线程把这一张合成好的图传成纹理显示。
void AndroidSurface::RenderToScreen(const Rect& src, const Rect& dst,
                                    int alpha) const {
  if (owner_ == nullptr) return;
  std::shared_ptr<AndroidSurface> target = owner_->frame_buffer();
  if (!target) return;
  if (owner_->window_transform.opacity != 255) {
    DrawWindowPixels(src, dst, alpha, nullptr, 0);
    return;
  }
  // 临时探针（v0.2.4 选项图标不显示）：前 30 次打到应用日志，看清 src/dst/alpha
  // 与源表面状态——若 alpha=0 或内容包围盒为空，就会"一个像素都不画"。
  {
    // 整屏 present 每帧都走这里，会瞬间吃光预算 → 只记**子表面**（选项窗口那种）。
    const bool full_screen_present =
        src.x() == 0 && src.y() == 0 && dst.x() == 0 && dst.y() == 0 &&
        src.width() == dst.width() && src.height() == dst.height() &&
        src.width() == size_.width() && src.height() == size_.height();
    static int probe = 0;
    // 只在显式打开 font_probe=1（渲染探针）时输出，平时不占日志。
    if (rlvm_android::FontProbeEnabled() && !full_screen_present &&
        ++probe <= 60) {
      char buf[320];
      std::snprintf(buf, sizeof(buf),
                    "rts-probe: src=(%d,%d,%dx%d) dst=(%d,%d,%dx%d) alpha=%d "
                    "src_size=%dx%d opaque=%d content=[%d,%d)-[%d,%d)",
                    src.x(), src.y(), src.width(), src.height(), dst.x(), dst.y(),
                    dst.width(), dst.height(), alpha, size_.width(),
                    size_.height(), pixels_opaque_ ? 1 : 0, content_x0_,
                    content_y0_, content_x1_, content_y1_);
      rlvm_android::AppendAppLogLine(buf);
    }
  }
  BlitToSurface(*target, src, dst, alpha, true);
}

void AndroidSurface::RenderToScreenAsColorMask(const Rect& src, const Rect& dst,
                                               const RGBAColour& colour,
                                               int filter) const {
  DrawWindowPixels(src, dst, colour.a(), &colour, filter);
}

void AndroidSurface::DrawWindowPixels(const Rect& src, const Rect& dst, int alpha,
                                      const RGBAColour* colour, int filter) const {
  if (!owner_ || alpha <= 0 || src.width() <= 0 || src.height() <= 0 ||
      dst.width() <= 0 || dst.height() <= 0) return;
  auto target = owner_->frame_buffer();
  if (!target) return;
  const auto transform = owner_->window_transform;
  const int y0 = transform.MapY(dst.y());
  const int h = transform.MapY(dst.y2()) - y0;
  if (h <= 0) return;
  const Rect area(dst.x(), y0, Size(dst.width(), h));
  const int opacity = Clamp255(alpha) * transform.opacity / 255;
  if (!opacity) return;
  const auto tint = colour ? PackRGBA(colour->r(), colour->g(), colour->b(), opacity) : 0;
  target->ExtendContentBounds(area.x(), y0, area.width(), h);
  ForEachPixel(area, target->GetSize(), [&](int x, int y) {
    const int sx = src.x() + int(int64_t(x - dst.x()) * src.width() / dst.width());
    const int sy = src.y() + int(int64_t(y - y0) * src.height() / h);
    if (!Contains(sx, sy)) return;
    const auto source = pixels_[static_cast<size_t>(sy) * size_.width() + sx];
    auto& pixel = target->pixels_[static_cast<size_t>(y) * target->size_.width() + x];
    pixel = colour ? rlvm_android::WindowMask(source, pixel, tint, filter)
                   : rlvm_android::SourceOver(source, pixel, AlphaOf(source) * opacity / 255);
  });
}

void AndroidSurface::RenderToScreen(const Rect& src, const Rect& dst,
                                    const int opacity[4]) const {
  if (owner_ == nullptr) return;
  std::shared_ptr<AndroidSurface> target = owner_->frame_buffer();
  if (!target) return;
  // 近似实现：四角不透明度取平均。上游用 GL 做双线性插值。
  const int average = (opacity[0] + opacity[1] + opacity[2] + opacity[3]) / 4;
  BlitToSurface(*target, src, dst, average, true);
}

void AndroidSurface::RenderSampledObject(const GraphicsObject& object,
                                         const Rect& src, const Rect& dst,
                                         const Rect& clip, int alpha) const {
  if (!owner_ || (is_notice_ && owner_->notices_muted()) || alpha <= 0) return;
  auto target = owner_->frame_buffer();
  if (!target) return;
  const Size screen = target->GetSize();
  const int opacity = Clamp255(alpha);
  target->ExtendContentBounds(clip.x(), clip.y(), clip.width(), clip.height());
  const auto& col = object.colour();
  const uint32_t colour = PackRGBA(Clamp255(col.r()), Clamp255(col.g()),
                                   Clamp255(col.b()), Clamp255(col.a()));
  rlvm_android::DrawMirroredPixels(
      src, dst, clip, size_, screen, [&](int x, int y, int sx, int sy) {
        const uint32_t s = pixels_[static_cast<size_t>(sy) * size_.width() + sx];
        const int a = AlphaOf(s) * opacity / 255;
        if (!a) return;
        uint32_t& d = target->pixels_[static_cast<size_t>(y) * screen.width() + x];
        const auto pixel = rlvm_android::ObjectColour(s, colour);
        d = a == 255 ? pixel : rlvm_android::SourceOver(pixel, d, a);
      });
}

void AndroidSurface::RenderToScreenAsObject(const GraphicsObject& rp,
                                            const Rect& src, const Rect& dst,
                                            int alpha) const {
  if (!owner_ || (is_notice_ && owner_->notices_muted())) return;
  std::shared_ptr<AndroidSurface> target = owner_->frame_buffer();
  if (!target) return;
  if (rp.colour().a() > 0) {
    RenderSampledObject(rp, src, dst, dst, alpha);
    return;
  }
  BlitToSurface(*target, src, dst, alpha, true);
}

void AndroidSurface::GetDCPixel(const Point& pos, int& r, int& g, int& b) const {
  if (!Contains(pos.x(), pos.y())) {
    r = g = b = 0;
    return;
  }
  const uint32_t p = pixels_[static_cast<size_t>(pos.y()) * size_.width() + pos.x()];
  r = RedOf(p);
  g = GreenOf(p);
  b = BlueOf(p);
}

Surface* AndroidSurface::Clone() const {
  AndroidSurface* copy = new AndroidSurface(size_, owner_);
  copy->pixels_ = pixels_;
  copy->is_notice_ = is_notice_;
  copy->region_table_ = region_table_;
  copy->region_table_explicit_ = region_table_explicit_;
  return copy;
}

// ---------------------------------------------------------------------------
// AndroidColourFilter
// ---------------------------------------------------------------------------

void AndroidColourFilter::Fill(const GraphicsObject& /*go*/, const Rect& /*screen_rect*/,
                               const RGBAColour& /*colour*/) {}

// ---------------------------------------------------------------------------
// AndroidGraphicsSystem
// ---------------------------------------------------------------------------

AndroidGraphicsSystem::AndroidGraphicsSystem(System& system, Gameexe& gameexe)
    : GraphicsSystem(system, gameexe) {
  SetScreenSize(GetScreenSize(gameexe));
  // 上游约定：DC0 是背景（haikei），DC1 起是各图形层。
  AllocateDC(0, screen_size());
  AllocateDC(1, screen_size());
}

void AndroidGraphicsSystem::BeginFrame() {
  // 一帧只读取一次面板开关，避免同一块公告的图层跨状态。
  notices_muted_ = rlvm_android::LbMuteEveDisplayWanted();
  // 每帧从干净缓冲开始（上游 GL 后端同样从清屏开始）。
  frames_.Begin(screen_size(), this);
  frames_.target()->Fill(RGBAColour(0, 0, 0, 255));
}

void AndroidGraphicsSystem::EndFrame() {
  // 影片（v0.2.3 / M3b）：解码在后台线程，这里把「当前该显示的帧」贴到帧缓冲
  // 最上层。没有影片在放时这个调用几乎不花钱（一次队列空判断）。
  rlvm_android::MovPlayer::Instance().CompositeInto(*frames_.target());
  frames_.Publish();
  ++frame_count_;
}

void AndroidGraphicsSystem::MarkScreenAsDirty(GraphicsUpdateType type) {
  GraphicsSystem::MarkScreenAsDirty(type);
  if (g_dirty_stats_enabled && type >= 0 && type < 5) {
    ++g_dirty_counts[type];
  }
}

std::shared_ptr<Surface> AndroidGraphicsSystem::EndFrameToSurface() {
  // 转场同时持有 before/after。移交当前画布，下一次 BeginFrame 再分配。
  return frames_.TakeSnapshot();
}

void AndroidGraphicsSystem::DumpGraphicsTree(std::ostream& tree) {
  // 只在工作画布绘制，避免调试按钮把半成品提交给 GL 或消耗影片帧。
  BeginFrame();
  DrawFrame(&tree);
}

void AndroidGraphicsSystem::AllocateDC(int dc, Size size) {
  auto& slot = display_contexts_[dc];
  if (!slot) {
    slot = std::make_shared<AndroidSurface>(size, this);
  } else if (slot->GetSize().width() < size.width() ||
             slot->GetSize().height() < size.height()) {
    slot->Resize(size);
  }
}

void AndroidGraphicsSystem::SetMinimumSizeForDC(int dc, Size size) {
  AllocateDC(dc, size);
}

void AndroidGraphicsSystem::FreeDC(int dc) {
  auto it = display_contexts_.find(dc);
  if (it == display_contexts_.end()) return;
  if (dc == 0 || dc == 1) {
    // DC0/DC1 是引擎的基本工作区，清空而不是移除。
    it->second->Fill(RGBAColour(0, 0, 0, 0));
  } else {
    display_contexts_.erase(it);
  }
}

std::shared_ptr<Surface> AndroidGraphicsSystem::GetHaikei() { return GetDC(0); }

std::shared_ptr<Surface> AndroidGraphicsSystem::GetDC(int dc) {
  auto it = display_contexts_.find(dc);
  if (it != display_contexts_.end()) return it->second;
  return std::shared_ptr<Surface>();
}

std::shared_ptr<Surface> AndroidGraphicsSystem::BuildSurface(const Size& size) {
  return std::make_shared<AndroidSurface>(size, this);
}

ColourFilter* AndroidGraphicsSystem::BuildColourFiller() {
  return new AndroidColourFilter();
}

std::shared_ptr<const Surface> AndroidGraphicsSystem::LoadSurfaceFromFile(
    const std::string& short_filename) {
  // 1) 用上游的查找层按 basename + 候选扩展名定位文件。
  //    返回的是不透明文件标识（普通路径后端下是真实路径，SAF 下是相对路径）。
  const boost::filesystem::path file_id =
      system().FindFile(short_filename, IMAGE_FILETYPES);
  if (file_id.empty()) {
    throw rlvm::Exception("Could not find image file \"" + short_filename + "\".");
  }

  std::shared_ptr<rlvm_android::GameFileSystem> file_system =
      rlvm_android::GetGameFileSystem();
  if (!file_system) {
    throw rlvm::Exception("No game file system is installed.");
  }

  // 2) 整份读入内存。图像解码器是缓冲区接口（GRPCONV::AssignConverter），
  //    本来就不按路径读文件，因此这里用 fd 读取即可，SAF 下同样成立。
  const int fd = file_system->OpenFd(file_id.string());
  if (fd < 0) {
    throw rlvm::Exception("Could not open image file: " + file_id.string());
  }
  std::vector<char> data;
  char chunk[16 * 1024];
  for (;;) {
    const ssize_t n = read(fd, chunk, sizeof(chunk));
    if (n <= 0) break;
    data.insert(data.end(), chunk, chunk + n);
  }
  close(fd);
  if (data.size() < 10) {
    throw rlvm::Exception("Image file is too small: " + file_id.string());
  }

  // Detect by content, including PNG replacements named *.g00.
  constexpr unsigned char signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (std::memcmp(data.data(), signature, sizeof(signature)) == 0) {
    auto surface = AndroidSurface::DecodePng(data, this);
    surface->SetNotice(rlvm_android::ClassifyPtUiAsset(short_filename) ==
                       rlvm_android::PtUiAsset::Notice);
    return surface;
  }

  // PDT, BMP and G00 use xclannad's BGRA decoder.
  std::unique_ptr<GRPCONV> converter(
      GRPCONV::AssignConverter(data.data(), static_cast<int>(data.size()),
                               short_filename.c_str()));
  if (converter == NULL) {
    throw SystemError("Failure in GRPCONV: unsupported image format.");
  }

  const int width = converter->Width();
  const int height = converter->Height();
  if (width <= 0 || height <= 0) {
    throw SystemError("Failure in GRPCONV: bad image dimensions.");
  }

  std::vector<uint32_t> pixels(static_cast<size_t>(width) * height, 0u);
  if (!converter->Read(reinterpret_cast<char*>(pixels.data()))) {
    throw SystemError("Failure decoding image: " + short_filename);
  }

  // 通道序转换。xclannad 的解码器输出 BGRA —— 上游据此创建 SDL 表面，掩码为
  // Rmask=0xff0000 / Gmask=0xff00 / Bmask=0xff / Amask=0xff000000，
  // 即内存字节序 B,G,R,A。而本移植的 Surface 用 RGBA（byte0=R），
  // 以便直接以 GL_RGBA / GL_UNSIGNED_BYTE 上传纹理，因此这里交换 R 与 B。
  for (uint32_t& pixel : pixels) {
    const uint32_t red = (pixel >> 16) & 0xFFu;
    const uint32_t blue = pixel & 0xFFu;
    pixel = (pixel & 0xFF00FF00u) | (blue << 16) | red;
  }

  // 4) 掩码判定与上游一致：整张图全不透明时不算掩码。
  bool is_mask = converter->IsMask();
  if (is_mask) {
    const size_t count = static_cast<size_t>(width) * height;
    bool all_opaque = true;
    for (size_t i = 0; i < count; ++i) {
      if ((pixels[i] & 0xff000000u) != 0xff000000u) {
        all_opaque = false;
        break;
      }
    }
    if (all_opaque) is_mask = false;
  }

  std::shared_ptr<AndroidSurface> surface =
      std::make_shared<AndroidSurface>(Size(width, height), this);
  surface->SetPixelsFromRGBA(pixels.data());
  surface->SetIsMask(is_mask);
  surface->SetNotice(rlvm_android::ClassifyPtUiAsset(short_filename) ==
                     rlvm_android::PtUiAsset::Notice);

  // GRP type-2 区域表：解码器已经把每个子图的矩形与原点偏移解析出来了，
  // 这里原样搬进表面。没有区域表的资源退化成「整张图一个子图」。
  // 这一步不能省：对象渲染的源矩形完全来自 GetPattern()。
  std::vector<Surface::GrpRect> region_table;
  region_table.reserve(converter->region_table.size());
  for (const GRPCONV::REGION& region : converter->region_table) {
    Surface::GrpRect pattern;
    // 上游约定：x2/y2 是闭区间，转成半开区间要 +1。
    pattern.rect = Rect(Point(region.x1, region.y1),
                        Point(region.x2 + 1, region.y2 + 1));
    pattern.originX = region.origin_x;
    pattern.originY = region.origin_y;
    region_table.push_back(pattern);
  }
  surface->SetRegionTable(std::move(region_table));

  // 图像加载日志：区分「文件根本没找到」与「找到了但解码结果是空的/全透明」。
  __android_log_print(ANDROID_LOG_INFO, kGraphicsLogTag,
                      "loaded \"%s\" %dx%d mask=%d patterns=%d bytes=%zu",
                      short_filename.c_str(), width, height, is_mask ? 1 : 0,
                      surface->GetNumPatterns(), data.size());

  return surface;
}
