/**
 * @file tests/unit/platform/linux/test_vaapi_speed.cpp
 * @brief The speed level requested from a VA-API encoder.
 */
#include "../../../tests_common.h"

#include <src/platform/linux/vaapi_speed.h>

namespace {
  constexpr std::uint32_t not_supported = 0x80000000;  // VA_ATTRIB_NOT_SUPPORTED

  TEST(VaapiSpeed, IntelDriversEncodeAtTheirFastestLevel) {
    EXPECT_EQ(va::fastest_speed_level("Intel iHD driver for Intel(R) Gen Graphics - 26.3.5 ()", 7), 7);
    EXPECT_EQ(va::fastest_speed_level("Intel i965 driver for Intel(R) Kaby Lake - 2.4.1", 2), 2);
  }

  TEST(VaapiSpeed, DriversWithTheirOwnNumberingKeepTheirDefault) {
    EXPECT_FALSE(va::fastest_speed_level("Mesa Gallium driver 26.2.4 for AMD Radeon Graphics (radeonsi, rembrandt)", 7));
    EXPECT_FALSE(va::fastest_speed_level("Splitted-Desktop Systems VDPAU backend for VA-API - 0.7.4", 7));
    EXPECT_FALSE(va::fastest_speed_level(nullptr, 7));
  }

  TEST(VaapiSpeed, NothingIsRequestedWithoutSeveralLevels) {
    const char *intel = "Intel iHD driver for Intel(R) Gen Graphics - 26.3.5 ()";
    EXPECT_FALSE(va::fastest_speed_level(intel, not_supported));
    EXPECT_FALSE(va::fastest_speed_level(intel, 0));
    EXPECT_FALSE(va::fastest_speed_level(intel, 1));
    // A count no encoder has is not a level to ask for.
    EXPECT_FALSE(va::fastest_speed_level(intel, 4096));
  }
}  // namespace
