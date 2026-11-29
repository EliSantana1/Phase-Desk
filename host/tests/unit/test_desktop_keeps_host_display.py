#!/usr/bin/env python3
"""Phase Desk Host: streaming the host's own screen leaves that screen as it is.

Sunshine changes no display by default. The client's size only shapes the stream's picture;
"automatic" resolution, refresh rate and HDR follow the client only on a virtual display. A
manual mode or "highest refresh rate" in the host settings, a client that asks for the host's
mode, or a frame generation fix still change the screen.
"""
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
helpers = (root / "src" / "platform" / "windows" / "display_helper_request_helpers.cpp").read_text()

keeps = helpers[helpers.index("bool SessionDisplayConfigurationHelper::keeps_physical_display_mode() const {"):]
keeps = keeps[:keeps.index("\n  }\n")]
assert "session_.virtual_display && !session_.virtual_display_device_id.empty() &&" in keeps
assert "!session_.virtual_display_failed" in keeps, "a failed virtual display falls back to the host's screen"
assert "!session_.client_display_mode_override" in keeps

standard = helpers[helpers.index("bool SessionDisplayConfigurationHelper::configure_standard("):]
standard = standard[:standard.index("SessionMonitorPositionHelper::SessionMonitorPositionHelper(")]
block = standard[standard.index("if (keeps_physical_display_mode()) {"):]
block = block[:block.index("if (should_force_refresh) {")]
assert "resolution_option_e::automatic" in block and "cfg_effective.m_resolution.reset();" in block
assert "refresh_rate_option_e::automatic" in block and "cfg_effective.m_refresh_rate.reset();" in block
assert "hdr_option_e::automatic" in block and "cfg_effective.m_hdr_state.reset();" in block
assert "should_force_refresh = gen1_framegen_fix || gen2_framegen_fix;" in block
assert "builder.set_action(DisplayApplyAction::Revert);" in block
# The kept screen is decided before any mode is applied.
assert standard.index("if (keeps_physical_display_mode()) {") < standard.index("apply_resolution_refresh_overrides(cfg_effective")
# Virtual displays still follow the client.
virtual = helpers[helpers.index("bool SessionDisplayConfigurationHelper::configure_virtual_display("):helpers.index("bool SessionDisplayConfigurationHelper::keeps_physical_display_mode() const {")]
assert "keeps_physical_display_mode" not in virtual
assert "apply_resolution_refresh_overrides(vd_cfg" in virtual
print("ok")
