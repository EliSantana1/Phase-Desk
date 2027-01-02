#!/usr/bin/env python3
"""Phase Desk Host: resuming with a different mode or scale is never ignored.

On Linux, a client resuming its own retained private display joined it
unchanged, so a new resolution or scale requested on reconnect was dropped.
The resume handler must compare the requested mode and scale with the live
output and, when they differ, prepare the display instead of joining it.

The same holds for another paired client that asks for a virtual display while
the owner is away: it got the owner's size. The display stays the owner's.
"""
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
source = (root / "src/nvhttp.cpp").read_text()

check = source.index("Resume asks for a different display mode or scale")
block_start = source.rindex("#ifdef __linux__", 0, check)
block = source[block_start:check]
joining = source.index("const bool joining_existing_game_output =", block_start)
assert block_start < check < joining, "the mode/scale check must run before deciding to join"
for needle in ('get_arg(args, "mode"', 'get_arg(args, "displayScale"', "desktop_output_geometry()",
               "secondary_game_client ? active_game.client_uuid : request_client_identity.uuid", "no_active_sessions &&",
               "(!secondary_game_client || other_client_wants_virtual)", 'get_arg(args, "virtualDisplay"'):
    assert needle in block, f"resume display check is missing: {needle}"
assert "retained_game_output.reset();" in source[block_start:joining] and \
       "retained_game_output_ready = false;" in source[block_start:joining], \
    "a differing request must stop the resume from joining the retained display"
decision = source[joining:source.index(");", joining)]
assert "(secondary_game_client && !private_display_for_other_client)" in decision, \
    "another client joins unchanged unless the display was prepared for it"

# A waiting session of the PC's own screen: nothing to join for a client that wants a virtual display.
start = source.index("bool end_unattended_desktop_for_virtual_display(")
idle = source[start:source.index("\n    }\n#endif", start)]
for needle in ('get_arg(args, "virtualDisplay"', "PERM::launch", "has_stream_session_activity()", "session.virtual_display",
               "is_secondary_game_client(session.client_uuid, caller_uuid)", "managed_client_identity_ids().empty()",
               "app->cmd.empty()", "app->detached.empty()", "app->prep_cmds.empty()"):
    assert needle in idle, f"ending an idle desktop session must check: {needle}"
assert idle.index("return false;") < idle.index("proc::proc.terminate("), "the checks come before the end"
print("PASS: resume prepares the display again when the requested mode or scale differs")
