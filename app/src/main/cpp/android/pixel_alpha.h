#pragma once

#include <cstdint>

namespace rlvm_android {

// Surfaces store straight RGBA, including intermediate text and digit layers.
// effective_alpha already includes both pixel coverage and object opacity.
inline uint32_t SourceOver(uint32_t src, uint32_t dst, unsigned effective_alpha) {
  if (!effective_alpha) return dst;
  constexpr uint32_t rgb = 0x00ffffffu;
  if (effective_alpha == 255) return (src & rgb) | 0xff000000u;
  const unsigned da = dst >> 24;
  if (!da) return (src & rgb) | (effective_alpha << 24);
  const unsigned inverse = 255 - effective_alpha;
  const unsigned sw = effective_alpha * 255;
  const unsigned dw = da * inverse;
  const unsigned sum = sw + dw;
  auto blend = [&](int shift) {
    const unsigned s = (src >> shift) & 255;
    const unsigned d = (dst >> shift) & 255;
    // Keep the screen path on a constant divisor.
    return da == 255 ? (s * effective_alpha + d * inverse + 127) / 255
                     : (s * sw + d * dw + sum / 2) / sum;
  };
  return blend(0) | (blend(8) << 8) | (blend(16) << 16) |
         (((sum + 127) / 255) << 24);
}

// objColour mixes RGB only. The original sprite still supplies coverage,
// and the object's opacity is applied separately by SourceOver.
inline uint32_t ObjectColour(uint32_t src, uint32_t colour) {
  const unsigned level = colour >> 24;
  if (!level) return src;
  const uint32_t coverage = src & 0xff000000u;
  if (level == 255) return coverage | (colour & 0x00ffffffu);
  auto channel = [&](int shift) {
    return (((src >> shift) & 255) * (255 - level) +
            ((colour >> shift) & 255) * level + 127) / 255;
  };
  return coverage | channel(0) | (channel(8) << 8) | (channel(16) << 16);
}

// A raw RGBA copy may introduce transparent holes. Source-over can never
// make an opaque destination translucent.
inline bool OpaqueAfterBlit(bool dst_opaque, bool src_opaque, bool raw_copy,
                            bool full_opacity, bool covers_destination) {
  if (raw_copy && !src_opaque) return false;
  return dst_opaque || (src_opaque && full_opacity && covers_destination);
}

// Match the two SDL window mask paths (shaders.cc and texture.cc).
inline uint32_t WindowMask(uint32_t src, uint32_t dst, uint32_t tint, int filter) {
  const unsigned a = ((src >> 24) * (tint >> 24) + 127) / 255;
  if (!a) return dst;
  auto channel = [&](int shift) {
    const unsigned t = (tint >> shift) & 255;
    if (filter) return (((src >> shift) & 255) * t + 127) / 255;
    const unsigned d = (dst >> shift) & 255;
    const unsigned loss = ((255 - t) * a + 127) / 255;
    return d > loss ? d - loss : 0u;
  };
  const uint32_t rgb = channel(0) | (channel(8) << 8) | (channel(16) << 16);
  return filter ? SourceOver(rgb, dst, a) : (dst & 0xff000000u) | rgb;
}

}  // namespace rlvm_android
