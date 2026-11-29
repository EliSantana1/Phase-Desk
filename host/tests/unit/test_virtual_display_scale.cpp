/**
 * @file tests/unit/test_virtual_display_scale.cpp
 * @brief Cross-platform virtual-display scaling policy tests.
 */
#include "../tests_common.h"

#include <src/virtual_display_scale.h>

TEST(VirtualDisplayScale, RecommendationTracksShortResolutionEdge) {
  EXPECT_EQ(virtual_display_scale::effective_percent(-1, 1920, 1080), 125u);
  EXPECT_EQ(virtual_display_scale::effective_percent(-1, 2560, 1440), 175u);
  EXPECT_EQ(virtual_display_scale::effective_percent(-1, 3024, 1890), 225u);
  EXPECT_EQ(virtual_display_scale::effective_percent(-1, 3840, 2160), 250u);
  EXPECT_EQ(virtual_display_scale::effective_percent(-1, 1440, 2560), 175u);
}

TEST(VirtualDisplayScale, PreserveUsesRetainedCompositorChoice) {
  EXPECT_DOUBLE_EQ(virtual_display_scale::effective_factor(0, 3840, 2160, 1.0, 1.75), 1.75);
  EXPECT_DOUBLE_EQ(virtual_display_scale::effective_factor(0, 3840, 2160, 1.25), 1.25);
}

TEST(VirtualDisplayScale, ExactAndRecommendedIgnoreRetainedChoice) {
  EXPECT_DOUBLE_EQ(virtual_display_scale::effective_factor(200, 1920, 1080, 1.0, 1.75), 2.0);
  EXPECT_DOUBLE_EQ(virtual_display_scale::effective_factor(-1, 2560, 1440, 1.0, 1.25), 1.75);
}

TEST(VirtualDisplayScale, ClientRequestForItsDisplayWinsOverTheHostSetting) {
  virtual_display_scale::display_memory_t memory;
  memory.requested_percent = 175;

  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, 0), 175);
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, -1), 175);
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, 150), 175);
}

TEST(VirtualDisplayScale, DisplayWithoutMemoryUsesTheHostSetting) {
  const virtual_display_scale::display_memory_t memory;

  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, 0), 0);
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, -1), -1);
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, 200), 200);
}

TEST(VirtualDisplayScale, RequestEndsWithItsSessionAndTheEarlierScaleReturns) {
  virtual_display_scale::display_memory_t memory;
  memory.requested_percent = 175;
  virtual_display_scale::note_applied(memory, 100);
  // A second session with another request does not replace what was there before any request.
  memory.requested_percent = 150;
  virtual_display_scale::note_applied(memory, 175);
  ASSERT_TRUE(memory.percent_before_request);
  EXPECT_EQ(*memory.percent_before_request, 100u);

  // The next session on this display asks for nothing: "keep the existing choice" is the earlier one.
  memory.requested_percent.reset();
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, 0), 100);
  // A host-wide exact or recommended setting still decides by itself.
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, 125), 125);
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, -1), -1);

  virtual_display_scale::note_applied(memory, 150);
  EXPECT_TRUE(memory.empty());
  EXPECT_EQ(virtual_display_scale::setting_for_display(memory, 0), 0);
}

TEST(VirtualDisplayScale, UnknownEarlierScaleIsNotRemembered) {
  virtual_display_scale::display_memory_t memory;
  memory.requested_percent = 175;
  virtual_display_scale::note_applied(memory, 0);

  EXPECT_FALSE(memory.percent_before_request);
}

