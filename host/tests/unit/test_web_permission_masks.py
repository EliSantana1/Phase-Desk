#!/usr/bin/env python3
"""Phase Desk Host: every permission the web UI offers survives saving and exists on the host.

The Devices page masks a device's permissions with PERMISSION_ALL before saving,
and the host masks them with PERM::_all. A permission missing from either mask is
silently dropped when saved.
"""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
web = root / "src_assets/common/assets/web"
view = (web / "views/DevicesView.vue").read_text()
editor = (web / "components/devices/ClientSettingsEditor.vue").read_text()
crypto = (root / "src/crypto_perm.h").read_text()

web_all = int(re.search(r"^const PERMISSION_ALL = (0x[0-9a-fA-F]+);", view, re.M).group(1), 16)
offered = {key: int(mask, 16) for key, mask in
           re.findall(r"\{ key: '(\w+)', mask: (0x[0-9a-fA-F]+) \}", editor)}
assert offered, "no permission options found in ClientSettingsEditor.vue"

# Evaluate the host's PERM enum (names, shifts and ors only).
body = re.search(r"enum class PERM\s*:\s*\w+\s*\{(.*?)\};", crypto, re.S).group(1)
values = {}
for name, expr in re.findall(r"^\s*(\w+)\s*=\s*([^,/]+?),?\s*(?://.*)?$", body, re.M):
    values[name] = eval(re.sub(r"\b([A-Za-z_]\w*)\b", lambda m: str(values[m.group(1)]), expr))
host_all = values["_all"]

for key, mask in offered.items():
    assert mask & web_all == mask, f"web PERMISSION_ALL drops '{key}' ({mask:#010x})"
    assert mask & host_all == mask, f"host PERM::_all drops '{key}' ({mask:#010x})"
    if key in values:
        assert values[key] == mask, f"'{key}' is {mask:#010x} in the web UI but {values[key]:#010x} on the host"
assert web_all & ~host_all == 0, f"web PERMISSION_ALL has bits the host doesn't know: {web_all & ~host_all:#010x}"
print(f"PASS: {len(offered)} web permissions survive saving and match the host")
