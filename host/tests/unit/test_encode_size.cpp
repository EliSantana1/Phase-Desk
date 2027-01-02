/**
 * @file tests/unit/test_encode_size.cpp
 * @brief A stream is never scaled up past its display, and keeps the requested shape.
 */
#include "../tests_common.h"

#include <src/video_encode_size.h>

namespace {
  using video::encode_size_t;
  using video::fit_encode_size_to_display;

  TEST(EncodeSize, DisplayInsideTheRequestIsEncodedWholeAtOneToOne) {
    // A 3:2 tablet asking a 1920x1080 host for 2304x1536: bars, not a squeezed 1620x1080.
    EXPECT_EQ(fit_encode_size_to_display(2304, 1536, 1920, 1080), (encode_size_t {1920, 1280}));
    // A 16:10 laptop asking a 2304x1536 host for 2880x1800: bars at the sides.
    EXPECT_EQ(fit_encode_size_to_display(2880, 1800, 2304, 1536), (encode_size_t {2458, 1536}));
    // Same shape: the display's own size.
    EXPECT_EQ(fit_encode_size_to_display(3840, 2160, 1920, 1080), (encode_size_t {1920, 1080}));
  }

  TEST(EncodeSize, LargerInOneDirectionIsEncodedAsAsked) {
    // The display is made smaller to fit, never larger; a smaller frame would only cost sharpness.
    EXPECT_EQ(fit_encode_size_to_display(1920, 1440, 2560, 1080), (encode_size_t {1920, 1440}));
    EXPECT_EQ(fit_encode_size_to_display(2560, 1080, 1920, 1200), (encode_size_t {2560, 1080}));
    // A screen in portrait, and a 3:2 tablet, seen on a 16:9 screen.
    EXPECT_EQ(fit_encode_size_to_display(1920, 1080, 1080, 1920), (encode_size_t {1920, 1080}));
    EXPECT_EQ(fit_encode_size_to_display(2560, 1440, 2304, 1536), (encode_size_t {2560, 1440}));
  }

  TEST(EncodeSize, RequestThatFitsIsEncodedAsAsked) {
    EXPECT_EQ(fit_encode_size_to_display(1920, 1080, 2560, 1440), (encode_size_t {1920, 1080}));
    EXPECT_EQ(fit_encode_size_to_display(2560, 1440, 2560, 1440), (encode_size_t {2560, 1440}));
  }

  TEST(EncodeSize, SizesAreEvenAndNeverLargerThanTheRequest) {
    for (const auto size : {fit_encode_size_to_display(1921, 1081, 1279, 1023),
                            fit_encode_size_to_display(1921, 1081, 1279, 1080),
                            fit_encode_size_to_display(2561, 1081, 1921, 1201)}) {
      EXPECT_EQ(size.width % 2, 0);
      EXPECT_EQ(size.height % 2, 0);
      EXPECT_LE(size.width, 2561);
      EXPECT_LE(size.height, 1081);
    }
  }

  TEST(EncodeSize, UnknownSizesChangeNothing) {
    EXPECT_EQ(fit_encode_size_to_display(2880, 1800, 0, 0), (encode_size_t {2880, 1800}));
    EXPECT_EQ(fit_encode_size_to_display(0, 0, 1920, 1080), (encode_size_t {0, 0}));
  }
}  // namespace
