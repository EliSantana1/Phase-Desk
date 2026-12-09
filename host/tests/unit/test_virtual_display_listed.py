#!/usr/bin/env python3
"""Phase Desk Host: Virtual Display is listed on the Applications page out of the box.

On Linux and Windows the app list gains Virtual Display once (apps.json version 3), like
Desktop: new installs and existing ones get it, a deleted one is never added back on its
own, and the Applications page can restore it. It is no longer a generated entry that
clients see but the Applications page doesn't.
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
src = root / "src"


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


process = (src / "process.cpp").read_text()
entry = (src / "builtin_virtual_display.h").read_text()
program = r'''
#include <algorithm>
#include <cassert>
#include <iostream>
#include <string>
#include <nlohmann/json.hpp>
#define VIRTUAL_DISPLAY_UUID "8902CB19-674A-403D-A587-41B092E900BA"
#ifndef PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED
#define PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED() 1
#endif
struct log_sink { template <class T> log_sink &operator<<(const T &) { return *this; } };
#define BOOST_LOG(level) log_sink {}
namespace proc {
''' + function(entry, "inline nlohmann::json builtin_virtual_display_entry()") + "\n" + \
    function(process, "void migration_v3(nlohmann::json &fileTree)") + r'''
}
using nlohmann::json;
int count(const json &tree) {
  return std::ranges::count_if(tree["apps"], [](const json &app) { return app.value("uuid", std::string {}) == VIRTUAL_DISPLAY_UUID; });
}
int main() {
  json fresh = {{"apps", json::array({{{"name", "Desktop"}}})}};
  proc::migration_v3(fresh);
#if !PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()
  assert(fresh["version"] == 3 && count(fresh) == 0);  // No virtual display on this host.
  std::cout << "ok\n";
  return 0;
#endif
  assert(fresh["version"] == 3 && count(fresh) == 1 && fresh["apps"].size() == 2);
  assert(fresh["apps"][1]["name"] == "Virtual Display" && fresh["apps"][1]["virtual-screen"] == true);
  proc::migration_v3(fresh);
  assert(count(fresh) == 1);                                    // Once only.
  json upgraded = {{"version", 2}, {"apps", json::array({{{"name", "Desktop"}}})}};
  proc::migration_v3(upgraded);
  assert(count(upgraded) == 1);                                 // Existing installs get it too.
  json removed = {{"version", 2}, {"apps", json::array()}, {"removed-system-apps", {{"virtual", proc::builtin_virtual_display_entry()}}}};
  proc::migration_v3(removed);
  assert(count(removed) == 0 && removed["version"] == 3);       // A deleted one stays deleted.
  json deleted_later = {{"version", 3}, {"apps", json::array()}};
  proc::migration_v3(deleted_later);
  assert(count(deleted_later) == 0);
  json edited = {{"version", 2}, {"apps", json::array({{{"name", "My Screen"}, {"uuid", VIRTUAL_DISPLAY_UUID}}})}};
  proc::migration_v3(edited);
  assert(count(edited) == 1 && edited["apps"][0]["name"] == "My Screen");  // Never duplicated or reset.
  std::cout << "ok\n";
}
'''
with tempfile.TemporaryDirectory() as work:
    work = Path(work)
    (work / "test.cpp").write_text(program)
    compiler = os.environ.get("CXX", "c++")
    subprocess.run([compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(work / "test.cpp"),
                    "-o", str(work / "test")], check=True)
    subprocess.run([str(work / "test")], check=True, timeout=10)
    # A host that can't create virtual displays (ARM64 Windows) never lists one.
    subprocess.run([compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unreachable-code",
                    "-DPHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()=0", str(work / "test.cpp"),
                    "-o", str(work / "test-none")], check=True)
    subprocess.run([str(work / "test-none")], check=True, timeout=10)

# The app list migrates to version 3, and the generated Windows entry is gone.
migrate = function(process, "void migrate(nlohmann::json &fileTree, const std::string &fileName)")
assert "int last_version = 3;" in migrate and "migration_v3(fileTree);" in migrate
assert "make_builtin_virtual_display" not in process
assert "#if PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()" in function(process, "void migration_v3(nlohmann::json &fileTree)")
support = (src / "virtual_display_support.h").read_text()
assert "#if defined(__linux__) || (defined(_WIN32) && !defined(__aarch64__) && !defined(_M_ARM64))" in support
assert '#include "virtual_display_support.h"' in entry
# The switch is function-like, so a file that tests it without the header fails to compile
# instead of reading it as 0 and switching virtual displays off on hosts that have them.
assert "#define PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED() 1" in support
for path in sorted(src.rglob("*")):
    if path.suffix in (".cpp", ".h") and path.name != "virtual_display_support.h":
        assert not re.search(r"PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED(?!\()", path.read_text(errors="replace")), path

# The Applications page can restore it once deleted, and deleting it records that.
confighttp = (src / "confighttp.cpp").read_text()
assert '"^/api/apps/system/(desktop|virtual|monitor|input)/restore$"' in confighttp
assert '{"virtual", "Virtual Display"}' in confighttp
assert re.search(r'VIRTUAL_DISPLAY_UUID \? "virtual"', confighttp)
assert 'restored = proc::builtin_virtual_display_entry();' in confighttp
print("ok")

# A host that can't create virtual displays streams the existing display when a client or app
# asks for one, instead of failing the launch on a virtual display catalog that can't exist.
nvhttp = (src / "nvhttp.cpp").read_text()
guard = nvhttp.index("#if !PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()")
assert "request_virtual_display = false;" in nvhttp[guard:guard + 600]
assert guard < nvhttp.index("Unable to verify the retained virtual display catalog")
print("ok")

# Joining a running session on such a host shares its screen: there is no virtual display
# catalog to protect, so the join check can't refuse it.
windows_vd = (src / "platform" / "windows" / "virtual_display.cpp").read_text()
shared = function(windows_vd, "bool allowsSharedCatalogCapture() {")
assert shared.index("#if !PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()") < shared.index("return true;") < shared.index("#endif")
assert '#include "src/virtual_display_support.h"' in windows_vd
print("ok")

# A host that can't create virtual displays says so in /serverinfo and launch replies, so
# clients offer no Virtual Display for it.
capable = nvhttp.index('tree.put("root.VirtualDisplayCapable", vd_possible);')
# A portable copy (portable.dat) has no driver to use: it offers no Virtual Display either.
assert "const bool vd_possible = !config::portable_mode();" in nvhttp[capable - 300:capable]
assert "#if defined(_WIN32) && PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()" in nvhttp[capable - 600:capable]
assert nvhttp.count('#if defined(_WIN32) && PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()\n') >= 3
assert 'tree.put("root.VirtualDisplayCapable", false);' in nvhttp
print("ok")

# Remote Monitor needs a virtual display, so a host that can't create one doesn't offer it:
# not to clients, not on the Applications page, and not as something to restore.
removed = function(nvhttp, "bool system_remote_app_removed(remote_session::control_e control)")
guard = removed.index("#if !PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()")
assert "control == remote_session::control_e::monitor) return true;" in removed[guard:removed.index("#endif", guard)]
seeded = function(confighttp, "bool ensure_remote_session_apps(nlohmann::json &file_tree)")
guard = seeded.index("#if !PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()")
assert 'file_tree["apps"].erase(*listed);' in seeded[guard:seeded.index("#endif", guard)]
assert 'std::string_view {key} == "virtual" || std::string_view {key} == "monitor") continue;' in confighttp
assert 'if (key == "virtual" || key == "monitor") throw std::invalid_argument' in confighttp
print("ok")

# On such a host the display helper sets every session up as an existing-display one, so a
# client that asks for a virtual display gets no "target identity is not ready" warning.
helper = (src / "platform" / "windows" / "display_helper_request_helpers.cpp").read_text()
decided = helper.index("#if PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()\n    const bool session_requests_virtual = session_.virtual_display")
assert "#else" in helper[decided:decided + 500] and "const bool session_requests_virtual = false;" in helper[decided:decided + 500]
assert '#include "src/virtual_display_support.h"' in helper
assert "disable_virtual_display_request();" in nvhttp[nvhttp.index("#if !PHASE_DESK_VIRTUAL_DISPLAY_SUPPORTED()"):][:900]
print("ok")

