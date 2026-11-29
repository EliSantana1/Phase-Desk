/**
 * @file src/builtin_virtual_display.h
 * @brief The Virtual Display entry on the Applications page.
 */
#pragma once

#include "process.h"
#include "virtual_display_support.h"

#include <nlohmann/json.hpp>

namespace proc {
  /**
   * @brief The Applications page entry for Virtual Display: a private screen sized to the
   * client, with the global commands like any listed application.
   */
  inline nlohmann::json builtin_virtual_display_entry() {
    return {
      {"name", "Virtual Display"},
      {"uuid", VIRTUAL_DISPLAY_UUID},
      {"image-path", "virtual_desktop.png"},
      {"virtual-screen", true},
      {"virtual-display-mode", "per_client"},
      {"auto-detach", true},
      {"exit-timeout", 5},
    };
  }
}  // namespace proc
