/**
 * @file src/virtual_display_support.h
 * @brief Whether this host can create virtual displays.
 */
#pragma once

// Hosts that can create a virtual display: Linux, and x64 Windows. ARM64 Windows loads only
// Microsoft-signed ARM64 drivers, and no virtual display driver the host can drive is one yet.
//
// Test it as `#if PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()`. The parentheses make a file that
// forgot this header fail to compile; a plain name would quietly read as 0 there and switch
// virtual displays off on hosts that have them.
#if defined(__linux__) || (defined(_WIN32) && !defined(__aarch64__) && !defined(_M_ARM64))
  #define PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED() 1
#else
  #define PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED() 0
#endif
