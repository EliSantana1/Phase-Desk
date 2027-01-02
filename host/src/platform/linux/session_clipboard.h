/**
 * @file src/platform/linux/session_clipboard.h
 * @brief Phase Desk Host: the desktop's clipboard (text), for "Shared clipboard".
 *
 * The clipboard belongs to the desktop user's Wayland session, which the machine host's own
 * account cannot reach. vibepollo-clipboard (packaging/linux), run as the desktop user by the
 * session broker, reads and sets it; the host talks to it over an abstract socket made for it,
 * after checking its uid and a one-time token. The helper is started when a device first asks
 * and stays until the host ends, because what a device copied is gone from the clipboard when
 * the program that put it there is. It reads the clipboard only when the host asks.
 */
#pragma once

#include <string>

namespace platf::session_clipboard {
  /** The clipboard's text; the last known one when the desktop did not answer in time, empty when there is none. */
  std::string get();

  /** Puts text into the clipboard. False when this desktop cannot do it. */
  bool set(const std::string &text);
}  // namespace platf::session_clipboard
