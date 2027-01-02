/**
 * @file src/lan_hosts.h
 * @brief Phase Desk: the other hosts on this computer's home network, for paired apps.
 *
 * An app that is away from home reaches the computers it is paired with over ZeroTier or
 * Tailscale. A computer at home it has never seen it cannot find there: Android gives apps no
 * announcements of a VPN network, and Tailscale's range is too large to search. So a host the
 * app IS paired with tells it which other hosts it sees at home and where they are
 * (lan_hosts_text.h has the format). The app asks each one itself before it lists it.
 */
#pragma once

#include <memory>
#include <string>

#include "platform/common.h"

namespace lan_hosts {
  /**
   * @brief Start watching the home network and asking the hosts found there who they are.
   * Announces nothing. Off with the config option pd_list_hosts = disabled.
   * @return Stops it when destroyed; nullptr when switched off or when this platform cannot watch.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> start();

  /// The text of the PdHosts field for a paired app's status answer; empty when nothing is known.
  std::string serverinfo_field();
}  // namespace lan_hosts
