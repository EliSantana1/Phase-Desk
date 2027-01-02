#pragma once

/**
 * A session window must not stay behind as a process without a window when its desktop goes
 * away (the compositor ended or crashed). SDL then asks the session to end, but the drawing thread can
 * sit in the graphics driver, waiting without a time limit for the compositor to hand back a
 * picture; the session waits for that thread, for good.
 *
 * Watches the compositor over a connection of its own. When it closes, the session gets a few
 * seconds for its normal end; after that the process ends by itself. Does nothing outside Wayland.
 */
namespace PdGone {
void watch(int secondsForANormalEnd);
}
