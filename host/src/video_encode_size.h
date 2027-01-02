/**
 * @file src/video_encode_size.h
 * @brief The picture size a stream is encoded at.
 */
#pragma once

#include <algorithm>
#include <cstdint>

namespace video {

  struct encode_size_t {
    int width;
    int height;

    bool operator==(const encode_size_t &) const = default;
  };

  /**
   * Phase Desk Host: a stream is never scaled up past its display, and keeps the requested shape.
   *
   * Scaling a 2304x1536 desktop up to a client's 2880x1800 adds no detail, and it can push the
   * picture past what the hardware encoder accepts (the Qualcomm encoders on ARM64 Windows
   * refuse 2880x1800@120). The encoded picture keeps the shape the client asked for, because
   * the client maps the mouse and touch onto that shape.
   * - A request that fits inside the display is encoded as asked.
   * - A display that fits inside the request is encoded whole at 1:1, in the smallest frame of
   *   the requested shape that holds it; the bars are part of the picture. Shrinking the
   *   requested shape until it fit the display squeezed the desktop instead: a 1920x1080 laptop
   *   asked for 2304x1536 by a 3:2 tablet was encoded at 1620x1080, visibly blurry (28/11/2026).
   * - Otherwise (larger in one direction, smaller in the other) it is encoded as asked too: the
   *   display is made smaller to fit, never larger, and the bars fill the rest. Shrinking the
   *   frame as well cost sharpness: a screen in portrait (1080x1920) asked for 1920x1080 was
   *   encoded at 1080x606, a 3:2 tablet (2304x1536) asked for 2560x1440 at 2304x1296.
   * Sizes are even, as 4:2:0 encoders require.
   */
  inline encode_size_t fit_encode_size_to_display(int requested_width, int requested_height, int display_width, int display_height) {
    if (requested_width <= 0 || requested_height <= 0 || display_width <= 0 || display_height <= 0 ||
        (requested_width <= display_width && requested_height <= display_height)) {
      return {requested_width, requested_height};
    }

    const std::int64_t rw = requested_width, rh = requested_height;
    const std::int64_t dw = display_width, dh = display_height;
    std::int64_t width;
    std::int64_t height;
    if (dw <= rw && dh <= rh) {
      // The whole display at 1:1; the bars go on the sides the requested shape is longer on.
      if (dw * rh >= dh * rw) {
        width = dw;
        height = std::min(rh, (dw * rh + rw - 1) / rw);
      } else {
        height = dh;
        width = std::min(rw, (dh * rw + rh - 1) / rh);
      }
    } else {
      width = rw;
      height = rh;
    }
    width &= ~std::int64_t {1};
    height &= ~std::int64_t {1};
    return {static_cast<int>(width < 2 ? 2 : width), static_cast<int>(height < 2 ? 2 : height)};
  }
}  // namespace video
