/**
 * @file tests/unit/platform/linux/test_kmsgrab_cursor.cpp
 * @brief Reading the pointer picture from a KMS cursor plane.
 */
#include "../../../tests_common.h"

#include <src/platform/linux/kmsgrab_cursor.h>
#include <vector>

namespace {
  using namespace platf::kms::cursor_image;

  TEST(KmsCursorImage, BothEightBitAlphaFormatsAreRead) {
    EXPECT_EQ(argb8888, 0x34325241u);
    EXPECT_EQ(abgr8888, 875708993u);  // the code KWin reported on an Intel GPU
    EXPECT_TRUE(layout_of(argb8888) == layout_e::bgra);
    EXPECT_TRUE(layout_of(abgr8888) == layout_e::rgba);
  }

  TEST(KmsCursorImage, OtherFormatsAreRefused) {
    EXPECT_FALSE(layout_of(fourcc('X', 'R', '2', '4')));
    EXPECT_FALSE(layout_of(fourcc('A', 'R', '3', '0')));
    EXPECT_FALSE(layout_of(fourcc('A', 'B', '4', 'H')));
    EXPECT_FALSE(layout_of(0));
  }

  TEST(KmsCursorImage, BlueFirstPixelsAreCopiedAsTheyAre) {
    const std::vector<std::uint8_t> src {1, 2, 3, 4, 5, 6, 7, 8};
    std::vector<std::uint8_t> dst(8);
    copy_as_bgra(dst.data(), src.data(), 8, 0, 0, 2, 1, layout_e::bgra);
    EXPECT_EQ(dst, src);
  }

  TEST(KmsCursorImage, RedFirstPixelsComeOutBlueFirst) {
    // Two pixels stored red, green, blue, alpha.
    const std::vector<std::uint8_t> src {0xaa, 0x10, 0xbb, 0xff, 0x01, 0x02, 0x03, 0x80};
    std::vector<std::uint8_t> dst(8);
    copy_as_bgra(dst.data(), src.data(), 8, 0, 0, 2, 1, layout_e::rgba);
    EXPECT_EQ(dst, (std::vector<std::uint8_t> {0xbb, 0x10, 0xaa, 0xff, 0x03, 0x02, 0x01, 0x80}));
  }

  TEST(KmsCursorImage, RowPaddingAndTheSourceOffsetAreSkipped) {
    // A 3x3 buffer with 4 bytes of padding per row. Pixel (x, y) holds
    // {10 * y + x, 0, 100 + 10 * y + x, 255}.
    constexpr std::size_t pitch = 3 * 4 + 4;
    std::vector<std::uint8_t> src(pitch * 3, 0xee);
    for (std::size_t y = 0; y < 3; ++y) {
      for (std::size_t x = 0; x < 3; ++x) {
        auto *pixel = &src[y * pitch + x * 4];
        pixel[0] = static_cast<std::uint8_t>(10 * y + x);
        pixel[1] = 0;
        pixel[2] = static_cast<std::uint8_t>(100 + 10 * y + x);
        pixel[3] = 255;
      }
    }

    std::vector<std::uint8_t> dst(2 * 2 * 4);
    copy_as_bgra(dst.data(), src.data(), pitch, 1, 1, 2, 2, layout_e::bgra);
    EXPECT_EQ(dst, (std::vector<std::uint8_t> {11, 0, 111, 255, 12, 0, 112, 255, 21, 0, 121, 255, 22, 0, 122, 255}));

    copy_as_bgra(dst.data(), src.data(), pitch, 1, 1, 2, 2, layout_e::rgba);
    EXPECT_EQ(dst, (std::vector<std::uint8_t> {111, 0, 11, 255, 112, 0, 12, 255, 121, 0, 21, 255, 122, 0, 22, 255}));
  }

  TEST(KmsCursorImage, FormatCodesAreNamedInLogs) {
    EXPECT_STREQ(fourcc_text(abgr8888).data(), "AB24");
    EXPECT_STREQ(fourcc_text(argb8888).data(), "AR24");
    EXPECT_STREQ(fourcc_text(1).data(), "????");
  }
}  // namespace
