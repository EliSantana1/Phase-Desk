#!/usr/bin/env python3
"""Phase Desk Host: a display switch never leaves the desktop with zero screens.

Starting a session turns outputs off only in a separate transaction, after the
private output is lit. Restoring turns outputs on before it turns any off. A
moment with no screen made KDE's power manager keep an idle dim it could no
longer lift, so a reconnect after sleep streamed a dark picture.
"""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[4]
linux = root / "src/platform/linux"
source = (linux / "private_display.cpp").read_text()

# Session start: the apply transaction itself never turns another output off.
start = source.index("std::vector<std::string> retire_arguments;")
end = source.index("// A newly enabled output can expose its requested HDR bit", start)
apply = source[start:end]
assert not re.search(r'\barguments\.push_back\([^;]*"disable"\)', apply), \
    "the session-start transaction turns an output off; it must go in retire_arguments"
assert not re.search(r'\barguments\.push_back\([^;]*"position\.0,0"\)', apply), \
    "an exclusive private output must not take 0,0 before the outputs there are retired"
primary = apply.index('"apply", diagnostic_policy::configuration_e::primary')
lit = apply.index("enabled(*output);", primary)
retire = apply.index('execute_configuration(retire_arguments, "retire replaced outputs")', lit)
assert primary < lit < retire, "outputs must be retired only after the private output is lit"

# Restore: a guard output is lit and verified before anything is turned off.
transaction = (linux / "private_display_restore_transaction.h").read_text()
guard = transaction.index('operations.configure(arguments.guard_activate, "topology restore guard activation")')
verified = transaction.index("operations.wait_snapshot(guard_snapshot, false)", guard)
deactivation = transaction.index('operations.configure(deactivate, "topology restore deactivation")')
assert guard < verified < deactivation, "restore must light a screen before turning any off"

print("PASS: session start and restore never leave the desktop with zero screens")
