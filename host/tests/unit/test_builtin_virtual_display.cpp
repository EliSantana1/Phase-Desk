/**
 * @file tests/unit/test_builtin_virtual_display.cpp
 * @brief The Virtual Display Applications entry, and the shared preparation lifetime of a listed desktop app.
 */
#include "../tests_common.h"

#include <mutex>
#include <src/builtin_virtual_display.h>
#include <src/prep_command_lifetime.h>
#include <thread>

namespace {
  // A listed app with the global commands, as parse() builds one.
  proc::ctx_t app_with_hooks(const config::sunshine_t &global) {
    proc::ctx_t app {};
    for (const auto &cmd : global.prep_cmds) {
      app.prep_cmds.emplace_back(std::string {cmd.do_cmd}, std::string {cmd.undo_cmd}, bool(cmd.elevated));
    }
    return app;
  }

  TEST(BuiltinVirtualDisplay, ApplicationsEntryIsAPrivateScreenForEachClient) {
    const auto entry = proc::builtin_virtual_display_entry();
    EXPECT_EQ(entry.at("uuid"), VIRTUAL_DISPLAY_UUID);
    EXPECT_EQ(entry.at("name"), "Virtual Display");
    EXPECT_EQ(entry.at("image-path"), "virtual_desktop.png");
    EXPECT_EQ(entry.at("virtual-screen"), true);
    EXPECT_EQ(entry.at("virtual-display-mode"), "per_client");
    EXPECT_EQ(entry.at("auto-detach"), true);
    EXPECT_EQ(entry.at("exit-timeout"), 5);
    EXPECT_FALSE(entry.contains("cmd"));
    EXPECT_FALSE(entry.contains("exclude-global-prep-cmd"));  // Global commands apply.
  }

  TEST(BuiltinVirtualDisplay, FailedPreparationRollsBackOnlyCompletedPrefixOnce) {
    config::sunshine_t global {};
    global.prep_cmds.emplace_back("prepare one", "undo one", false);
    global.prep_cmds.emplace_back("prepare failing", "undo failing", false);
    global.prep_cmds.emplace_back("prepare unreached", "undo unreached", false);
    const auto app = app_with_hooks(global);
    auto next = app.prep_cmds.cbegin();
    std::vector<std::string> ran;
    EXPECT_FALSE(proc::command_lifetime::prepare(next, app.prep_cmds.cend(), [&](const auto &cmd) {
      ran.push_back(cmd.do_cmd);
      return cmd.do_cmd != "prepare failing";
    }));
    const auto undo = [&](const auto &cmd) {
      ran.push_back(cmd.undo_cmd);
    };
    proc::command_lifetime::undo(next, app.prep_cmds.cbegin(), undo);
    proc::command_lifetime::undo(next, app.prep_cmds.cbegin(), undo);
    EXPECT_EQ(ran, (std::vector<std::string> {"prepare one", "prepare failing", "undo one"}));
  }

  TEST(BuiltinVirtualDisplay, FirstPreparationFailureHasNothingToUndo) {
    config::sunshine_t global {};
    global.prep_cmds.emplace_back("fails", "must not undo", false);
    const auto app = app_with_hooks(global);
    auto next = app.prep_cmds.cbegin();
    EXPECT_FALSE(proc::command_lifetime::prepare(next, app.prep_cmds.cend(), [](const auto &) {
      return false;
    }));
    proc::command_lifetime::undo(next, app.prep_cmds.cbegin(), [](const auto &) {
      FAIL() << "No prep completed";
    });
  }

  TEST(BuiltinVirtualDisplay, LaunchFailureAfterPreparationAndTerminationUndoInReverseOrder) {
    config::sunshine_t global {};
    global.prep_cmds.emplace_back("first", "undo first", false);
    global.prep_cmds.emplace_back("", "undo only", false);
    global.prep_cmds.emplace_back("last", "undo last", false);
    const auto app = app_with_hooks(global);
    auto next = app.prep_cmds.cbegin();
    std::vector<std::string> ran;
    ASSERT_TRUE(proc::command_lifetime::prepare(next, app.prep_cmds.cend(), [&](const auto &cmd) {
      ran.push_back(cmd.do_cmd);
      return true;
    }));
    // The app owns one completed prefix while clients join, leave and resume.
    // No preparation runs per client. Failed app launch and final termination
    // both consume this same prefix, with repeated cleanup becoming a no-op.
    const auto undo = [&](const auto &cmd) {
      ran.push_back(cmd.undo_cmd);
    };
    proc::command_lifetime::undo(next, app.prep_cmds.cbegin(), undo);
    proc::command_lifetime::undo(next, app.prep_cmds.cbegin(), undo);
    EXPECT_EQ(ran, (std::vector<std::string> {"first", "last", "undo last", "undo only", "undo first"}));
  }

  TEST(BuiltinVirtualDisplay, ConcurrentClientsShareOnePreparationCursorUnderLifecycleGate) {
    config::sunshine_t global {};
    global.prep_cmds.emplace_back("prepare", "undo", false);
    const auto app = app_with_hooks(global);
    auto next = app.prep_cmds.cbegin();
    std::mutex lifecycle_gate;
    std::vector<std::string> ran;
    // Launch/resume admission and cleanup hold the transport lifecycle gate.
    // The cursor belongs to the shared app and is not reset for another client.
    const auto attach = [&] {
      std::lock_guard lock(lifecycle_gate);
      EXPECT_TRUE(proc::command_lifetime::prepare(next, app.prep_cmds.cend(), [&](const auto &cmd) {
        ran.push_back(cmd.do_cmd);
        return true;
      }));
    };
    std::thread first(attach), second(attach);
    first.join();
    second.join();
    EXPECT_EQ(ran, (std::vector<std::string> {"prepare"}));
    const auto cleanup = [&] {
      std::lock_guard lock(lifecycle_gate);
      proc::command_lifetime::undo(next, app.prep_cmds.cbegin(), [&](const auto &cmd) {
        ran.push_back(cmd.undo_cmd);
      });
    };
    std::thread first_cleanup(cleanup), second_cleanup(cleanup);
    first_cleanup.join();
    second_cleanup.join();
    EXPECT_EQ(ran, (std::vector<std::string> {"prepare", "undo"}));
  }
}  // namespace
