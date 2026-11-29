/**
 * @file src/platform/linux/kmsgrab_cursor.h
 * @brief Read the pointer picture a compositor puts on a KMS cursor plane.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

namespace platf::kms::cursor_image {
  constexpr std::uint32_t fourcc(char a, char b, char c, char d) noexcept {
    return std::uint32_t(std::uint8_t(a)) | std::uint32_t(std::uint8_t(b)) << 8 |
           std::uint32_t(std::uint8_t(c)) << 16 | std::uint32_t(std::uint8_t(d)) << 24;
  }

  // DRM_FORMAT_ARGB8888 and DRM_FORMAT_ABGR8888. kmsgrab.cpp checks both
  // against libdrm, so this header needs no DRM headers of its own.
  inline constexpr std::uint32_t argb8888 = fourcc('A', 'R', '2', '4');
  inline constexpr std::uint32_t abgr8888 = fourcc('A', 'B', '2', '4');

  /// Order of the colour bytes of one cursor pixel in memory.
  enum class layout_e {
    bgra,  ///< ARGB8888, the order the rest of capture works with.
    rgba,  ///< ABGR8888, red and blue trade places.
  };

  /**
   * @brief How a cursor plane's pixels are laid out, if capture can read them.
   *
   * A compositor that fills the cursor buffer with the CPU uses ARGB8888. One
   * that allocates it on the GPU may pick ABGR8888 instead: KWin does on
   * Intel. Both are 8 bits a channel with alpha and differ only in byte order.
   */
  inline std::optional<layout_e> layout_of(std::uint32_t format) noexcept {
    switch (format) {
      case argb8888:
        return layout_e::bgra;
      case abgr8888:
        return layout_e::rgba;
      default:
        return std::nullopt;
    }
  }

  /// A format code as its four characters, for log lines.
  inline std::array<char, 5> fourcc_text(std::uint32_t format) noexcept {
    std::array<char, 5> text {};
    for (int index = 0; index < 4; ++index) {
      const auto character = static_cast<char>((format >> (8 * index)) & 0xff);
      text[index] = character >= 0x20 && character < 0x7f ? character : '?';
    }
    return text;
  }

  /**
   * @brief Copy a rectangle of a mapped cursor buffer as tightly packed BGRA.
   *
   * Each row is read from the mapping once, front to back, because the mapping
   * may be GPU memory that is slow to read.
   */
  inline void copy_as_bgra(std::uint8_t *dst, const std::uint8_t *src, std::size_t pitch, std::size_t src_x, std::size_t src_y, std::size_t width, std::size_t height, layout_e layout) noexcept {
    const auto row_bytes = width * 4;
    for (std::size_t y = 0; y < height; ++y) {
      auto *row = dst + y * row_bytes;
      std::memcpy(row, src + (y + src_y) * pitch + src_x * 4, row_bytes);
      if (layout == layout_e::rgba) {
        for (std::size_t x = 0; x < row_bytes; x += 4) {
          std::swap(row[x], row[x + 2]);
        }
      }
    }
  }
}  // namespace platf::kms::cursor_image
