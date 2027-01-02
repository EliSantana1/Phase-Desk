#ifdef NDEBUG
  #undef NDEBUG
#endif

// The pointer map of a running capture follows the desktop (src/input_geometry_policy.h).
//
// The fault this guards against: a desktop session runs, then a Remote Monitor is added. The
// desktop is now wider, but the capture keeps running with the same generation and without
// platform snapshots (sequence 0). The new size was read and thrown away, and the PC's pointer
// moved 1.94 times too far.
#include "../../src/input_geometry_policy.h"

#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>
#include <optional>

namespace {
  struct port_t {
    int offset_x = 0, offset_y = 0, width = 2880, height = 1800;
    std::string output_name = "HDMI-A-1";
    int env_width = 1920, env_height = 1080;
    float client_offsetX = 0, client_offsetY = 90, scalar_inv = 0.667f, scalar_tpcoords = 1.25f;
    int env_logical_width = 1536, env_logical_height = 864;
    std::uint64_t capture_generation = 7, geometry_sequence = 0;
    bool geometry_valid = true;
  };

  // The small part of safe::event_t these functions use.
  struct event_t {
    std::optional<port_t> value;
    int raised = 0;

    std::optional<port_t> view(std::chrono::milliseconds) const { return value; }
    template<class Stale>
    bool raise_monotonic(port_t next, Stale &&stale) {
      if (value && stale(next, *value)) return false;
      value = std::move(next);
      ++raised;
      return true;
    }
  };

  platf::input_geometry_snapshot_t snapshot_of(const port_t &p) {
    platf::input_geometry_snapshot_t s;
    s.capture_generation = p.capture_generation;
    s.geometry_sequence = p.geometry_sequence;
    s.valid = p.geometry_valid;
    s.offset_x = p.offset_x;
    s.offset_y = p.offset_y;
    s.desktop_width = p.env_width;
    s.desktop_height = p.env_height;
    return s;
  }

  port_t with_monitor(port_t p) {
    p.env_width = 1536 + 2880;
    p.env_height = 1800;
    p.env_logical_width = 2976;
    p.env_logical_height = 900;
    return p;
  }
}  // namespace

int main() {
  using namespace input::geometry;
  auto event = std::make_shared<event_t>();
  transport_t transport;
  port_t installed;
  int cancelled = 0;
  const auto install = [&] {
    return transport.refresh_from_event(snapshot_of(*event->value), installed, *event->value, [&] { ++cancelled; });
  };

  // The desktop session starts.
  publish_port_if_geometry_changed(event, port_t {});
  assert(event->raised == 1);
  assert(install() == snapshot_result_e::initial);

  // Every encoded frame looks again. Nothing changed: nothing is published.
  publish_port_if_geometry_changed(event, port_t {});
  assert(event->raised == 1);

  // A Remote Monitor is added: same capture, wider desktop.
  publish_port_if_geometry_changed(event, with_monitor({}));
  assert(event->raised == 2);
  assert(install() == snapshot_result_e::updated);
  assert(installed.env_logical_width == 2976 && installed.env_logical_height == 900);
  assert(installed.env_width == 1536 + 2880);
  assert(cancelled == 1);

  // And removed again.
  publish_port_if_geometry_changed(event, port_t {});
  assert(event->raised == 3);
  assert(install() == snapshot_result_e::updated);
  assert(installed.env_logical_width == 1536 && installed.env_width == 1920);

  // Only the scale changed: the pixels stay, the logical size moves.
  auto scaled = port_t {};
  scaled.env_logical_width = 1920;
  scaled.env_logical_height = 1080;
  scaled.scalar_tpcoords = 1.0f;
  publish_port_if_geometry_changed(event, scaled);
  assert(event->raised == 4);
  install();
  assert(installed.env_logical_width == 1920 && installed.scalar_tpcoords == 1.0f);

  // A late look by the capture that ended must not win over its successor.
  auto next = with_monitor({});
  next.capture_generation = 8;
  publish_port_if_geometry_changed(event, next);
  assert(event->raised == 5);
  assert(install() == snapshot_result_e::updated);
  publish_port_if_geometry_changed(event, port_t {});  // generation 7
  assert(event->raised == 5);
  assert(event->value->capture_generation == 8);

  // Platform snapshots (Windows) keep their own order: the sequence decides, not the map.
  auto sequenced = next;
  sequenced.geometry_sequence = 3;
  publish_port_if_geometry_changed(event, sequenced);
  assert(event->raised == 6);
  assert(install() == snapshot_result_e::updated);
  auto same_sequence = sequenced;
  same_sequence.env_width = 1;
  publish_port_if_geometry_changed(event, same_sequence);
  assert(event->raised == 6);
  auto older = sequenced;
  older.geometry_sequence = 2;
  publish_port_if_geometry_changed(event, older);
  assert(event->raised == 6);

  std::cout << "input geometry: all checks passed\n";
  return 0;
}
