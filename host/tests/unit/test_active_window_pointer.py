#!/usr/bin/env python3
"""Phase Desk Host: an app takes the pointer over only from a fullscreen active window.

A hidden pointer alone isn't enough: desktops also hide it while typing and redraw it
over panels and tooltips. The pointer notice says "taken over" only when the pointer is
hidden and the active window is fullscreen, or when the desktop doesn't say which window
is active. The desktop's window list is only read, never changed.
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
src = root / "src"

# 1. The rule itself, compiled and run.
driver = r'''
#include "pointer_state.h"
#include <cstdio>
#include <cstdlib>
using pointer_state::app_has_pointer;
#define CHECK(x) do { if (!(x)) { std::printf("failed: %s\n", #x); std::exit(1); } } while (0)
int main() {
  CHECK(!app_has_pointer());                         // nothing captured yet
  pointer_state::report_visible(false);
  CHECK(app_has_pointer() == true);                  // desktop doesn't say: hidden decides
  pointer_state::report_fullscreen_window(false);
  CHECK(app_has_pointer() == false);                 // hidden over a window or panel
  pointer_state::report_fullscreen_window(true);
  CHECK(app_has_pointer() == true);                  // hidden by a fullscreen window
  pointer_state::report_visible(true);
  CHECK(app_has_pointer() == false);                 // fullscreen, pointer shown
  pointer_state::report_fullscreen_window(std::nullopt);
  pointer_state::report_visible(false);
  CHECK(app_has_pointer() == true);
  return 0;
}
'''
with tempfile.TemporaryDirectory() as work:
    work = Path(work)
    (work / "driver.cpp").write_text(driver)
    compiler = os.environ.get("CXX", "c++")
    subprocess.run([compiler, "-std=c++20", "-I", str(src), str(work / "driver.cpp"),
                    str(src / "pointer_state.cpp"), "-o", str(work / "driver")], check=True)
    subprocess.run([str(work / "driver")], check=True)

# 2. The pointer notice uses that rule, and each session that sends notices keeps the watch.
stream = (src / "stream.cpp").read_text()
notice = stream[stream.index("void send_pointer_notice_if_settled"):]
notice = notice[:notice.index("control_pointer_state_t plaintext")]
assert "pointer_state::app_has_pointer()" in notice, "the notice must use app_has_pointer"
assert "pointer_state::visible()" not in notice, "the notice must not use the bare pointer visibility"
assert re.search(r"pointer_notice\.active_window_watch = active_window::watch_fullscreen\(\);", stream)

# 3. Every platform builds a watch.
cmake = root / "cmake" / "compile_definitions"
assert "src/active_window.cpp" in (cmake / "common.cmake").read_text()
assert "src/platform/linux/active_window.cpp" in (cmake / "linux.cmake").read_text()
assert "src/active_window_unsupported.cpp" in (cmake / "linux.cmake").read_text()
assert "src/platform/windows/active_window.cpp" in (cmake / "windows.cmake").read_text()
assert "src/active_window_unsupported.cpp" in (cmake / "macos.cmake").read_text()

# 4. The observer only reads the window list: its only requests are the ones that subscribe
#    to a window and let go of it.
observer = (root / "packaging" / "linux" / "vibepollo-display-observer.c").read_text()
requests = set(re.findall(r"\b(org_kde_plasma_window(?:_management)?_[a-z_]+|zwlr_foreign_toplevel_(?:handle|manager)_v1_[a-z_]+)\(", observer))
allowed = {
    "org_kde_plasma_window_management_get_window_by_uuid",
    "org_kde_plasma_window_management_add_listener",
    "org_kde_plasma_window_add_listener",
    "org_kde_plasma_window_destroy",
    "zwlr_foreign_toplevel_manager_v1_add_listener",
    "zwlr_foreign_toplevel_handle_v1_add_listener",
    "zwlr_foreign_toplevel_handle_v1_destroy",
}
assert requests <= allowed, f"the observer must not change windows: {sorted(requests - allowed)}"
assert '"--windows"' in observer and 'puts("NONE")' in observer
print("ok")
