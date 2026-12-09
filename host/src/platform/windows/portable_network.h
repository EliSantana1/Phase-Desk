/**
 * @file src/platform/windows/portable_network.h
 * @brief Phase Desk Host portable: lets other computers reach it (Windows Firewall rule).
 */
#pragma once

namespace portable_network {
  /**
   * @brief Starting the program is all the user does: when Windows Firewall has no rule that lets
   * this program accept connections, the host adds one (Windows asks for an administrator's Yes,
   * or approves on its own where it is set to). It asks once per program location: after a No it
   * doesn't ask again ("Allow network access.cmd" in the folder asks again). Runs in the
   * background, so the host starts meanwhile.
   */
  void ensure_allowed();
}  // namespace portable_network
