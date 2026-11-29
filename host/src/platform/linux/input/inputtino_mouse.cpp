/**
 * @file src/platform/linux/input/inputtino_mouse.cpp
 * @brief Definitions for inputtino mouse input handling.
 */
// lib includes
#include <atomic>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <thread>
#include <boost/locale.hpp>
#include <inputtino/input.hpp>
#include <libevdev/libevdev.h>

// local includes
#include "inputtino_common.h"
#include "inputtino_mouse.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/utility.h"

using namespace std::literals;

namespace platf::mouse {

  namespace {
    // 0 unknown, 1 flat, 2 not available (another compositor, or no KWin support).
    std::atomic_int pointer_flat_state {0};
  }

  void ensure_flat_pointer(input_raw_t *raw) {
    if (!raw || !raw->mouse) return;
    for (const auto &device : (*raw->mouse).get_nodes()) {
      const auto node = std::filesystem::path(device).filename().string();
      if (node.rfind("event", 0) != 0) continue;
      // Only the relative device: the absolute one has no acceleration, and asking would only
      // make the helper refuse it (and log that it did).
      {
        std::ifstream name_file("/sys/class/input/" + node + "/device/name");
        std::string name;
        std::getline(name_file, name);
        if (name.find("(absolute)") != std::string::npos) continue;
      }
      std::thread([node]() {
        const bool machine_host = std::getenv("VIBEPOLLO_MACHINE_HOST") != nullptr;
        GSubprocess *process = machine_host ?
          g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE, nullptr,
                           "/usr/libexec/vibeshine/vibepollo-session-exec", "pointer-flat", node.c_str(), nullptr) :
          g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE, nullptr,
                           "/usr/libexec/vibeshine/vibepollo-touch-map", "pointer-flat", node.c_str(), nullptr);
        if (!process) return;
        int result = -1;
        if (g_subprocess_wait(process, nullptr, nullptr) && g_subprocess_get_if_exited(process)) {
          result = g_subprocess_get_exit_status(process);
        }
        g_object_unref(process);
        if (result == 0) {
          if (pointer_flat_state.exchange(1) != 1) BOOST_LOG(info) << "Virtual mouse " << node << ": flat pointer acceleration";
        }
        else if (result == 3) {
          pointer_flat_state = 2;
        }
        else if (result != 126) {
          // 126: the absolute device, which has no acceleration to set.
          BOOST_LOG(warning) << "Virtual mouse " << node << ": could not set flat pointer acceleration (" << result << ")";
        }
      }).detach();
    }
  }

  bool flat_pointer_available() {
    return pointer_flat_state.load() != 2;
  }

  void move(input_raw_t *raw, int deltaX, int deltaY) {
    if (raw->mouse) {
      (*raw->mouse).move(deltaX, deltaY);
    }
    raw->abs_motion.valid = false;  // relative mode in between: the next position starts afresh
  }

  void move_abs(input_raw_t *raw, const touch_port_t &touch_port, float x, float y) {
    if (!raw->mouse) {
      return;
    }
    // Phase Desk Host: a position is also sent as the movement it makes, on the relative
    // device (flat, 1:1 in desktop logical pixels, the units of x and y here). An app that
    // locks the pointer (a game, a 3D view) gets only movement from the compositor, and a
    // position carries none, so it saw nothing in remote desktop mode. Unlocked, the movement
    // lands the pointer where the position then puts it exactly, as before. After a pause, a
    // switch from relative mode or another output, the position only re-anchors: the cursor
    // re-entering the window elsewhere must not swing a locked view.
    auto &m = raw->abs_motion;
    const auto now = std::chrono::steady_clock::now();
    const bool continuous = m.valid && m.width == touch_port.width && m.height == touch_port.height &&
                            m.output == touch_port.output_name && now - m.at < std::chrono::milliseconds(250);
    if (continuous) {
      const float fx = (x - m.x) + m.carry_x;
      const float fy = (y - m.y) + m.carry_y;
      const int dx = static_cast<int>(fx);
      const int dy = static_cast<int>(fy);
      m.carry_x = fx - static_cast<float>(dx);
      m.carry_y = fy - static_cast<float>(dy);
      if (dx != 0 || dy != 0) {
        (*raw->mouse).move(dx, dy);
      }
    } else {
      m.carry_x = m.carry_y = 0;
    }
    (*raw->mouse).move_abs(x, y, touch_port.width, touch_port.height);
    m.valid = true;
    m.x = x;
    m.y = y;
    m.width = touch_port.width;
    m.height = touch_port.height;
    m.output = touch_port.output_name;
    m.at = now;
  }

  void button(input_raw_t *raw, int button, bool release) {
    if (raw->mouse) {
      inputtino::Mouse::MOUSE_BUTTON btn_type;
      switch (button) {
        case BUTTON_LEFT:
          btn_type = inputtino::Mouse::LEFT;
          break;
        case BUTTON_MIDDLE:
          btn_type = inputtino::Mouse::MIDDLE;
          break;
        case BUTTON_RIGHT:
          btn_type = inputtino::Mouse::RIGHT;
          break;
        case BUTTON_X1:
          btn_type = inputtino::Mouse::SIDE;
          break;
        case BUTTON_X2:
          btn_type = inputtino::Mouse::EXTRA;
          break;
        default:
          BOOST_LOG(warning) << "Unknown mouse button: " << button;
          return;
      }
      if (release) {
        (*raw->mouse).release(btn_type);
      } else {
        (*raw->mouse).press(btn_type);
      }
    }
  }

  void scroll(input_raw_t *raw, int high_res_distance) {
    if (raw->mouse) {
      (*raw->mouse).vertical_scroll(high_res_distance);
    }
  }

  void hscroll(input_raw_t *raw, int high_res_distance) {
    if (raw->mouse) {
      (*raw->mouse).horizontal_scroll(high_res_distance);
    }
  }

  util::point_t get_location(input_raw_t *raw) {
    if (raw->mouse) {
      // TODO: decide what to do after https://github.com/games-on-whales/inputtino/issues/6 is resolved.
      // TODO: auto x = (*raw->mouse).get_absolute_x();
      // TODO: auto y = (*raw->mouse).get_absolute_y();
      return {0, 0};
    }
    return {0, 0};
  }
}  // namespace platf::mouse
