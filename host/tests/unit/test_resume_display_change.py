#!/usr/bin/env python3
"""Phase Desk Host: resuming with a different mode or scale is never ignored.

On Linux, a client resuming its own retained private display joined it
unchanged, so a new resolution or scale requested on reconnect was dropped.
The resume handler must compare the requested mode and scale with the live
output and, when they differ, prepare the display instead of joining it.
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
               "output_for_client(request_client_identity.uuid)", "!secondary_game_client"):
    assert needle in block, f"resume display check is missing: {needle}"
assert "retained_game_output.reset();" in source[block_start:joining] and \
       "retained_game_output_ready = false;" in source[block_start:joining], \
    "a differing request must stop the resume from joining the retained display"
print("PASS: resume prepares the display again when the requested mode or scale differs")
