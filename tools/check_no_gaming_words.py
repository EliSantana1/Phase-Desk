#!/usr/bin/env python3
"""Every place in the v2 web interface where gaming wording, icons or entries can appear,
and whether it is already behind Compatibility Options."""
import json
import re
from pathlib import Path

WEB = Path(__file__).resolve().parents[1] / "host/src_assets/common/assets/web"
WORDS = re.compile(r"\b(games?|gaming|gamepads?|controllers?|joysticks?|rumble|haptics?|dualsense|ds4|ds5|xbox|playstation|"
                   r"steam|playnite|lutris|mangohud|rtss|lossless|frame ?gen\w*|vigem|big ?picture|proton|igdb|box ?art|cover ?art)\b", re.I)


def flatten(d, prefix=""):
    for k, v in d.items():
        key = f"{prefix}.{k}" if prefix else k
        if isinstance(v, dict):
            yield from flatten(v, key)
        elif isinstance(v, str):
            yield key, v


strings = dict(flatten(json.loads((WEB / "public/assets/locale/en.json").read_text())))
strings.update(flatten(json.loads((WEB / "public/assets/locale/ui/en.json").read_text())))
gaming_keys = {k for k, v in strings.items() if WORDS.search(v)}

sources = [p for p in WEB.rglob("*") if p.suffix in (".vue", ".ts") and "node_modules" not in p.parts
           and "e2e" not in p.parts and not p.name.endswith((".test.ts", ".d.ts")) and "scripts" not in p.parts]
report = {}
for p in sorted(sources):
    text = p.read_text(errors="ignore")
    rel = str(p.relative_to(WEB))
    hits = set()
    for key in gaming_keys:
        if f"'{key}'" in text or f'"{key}"' in text or f"`{key}`" in text:
            hits.add(f"text: {strings[key][:90]}")
    # Literal wording in templates/scripts (not identifiers): words inside quotes or between tags
    for m in re.finditer(r"""(['"`>])([^'"`<>\n]{0,120}?)\1?""", text):
        pass
    for m in re.finditer(r"""(?:'([^'\n]*)'|"([^"\n]*)"|>([^<>{}\n]+)<)""", text):
        literal = next(g for g in m.groups() if g is not None)
        if WORDS.search(literal) and not literal.startswith(("ui.", "config.", "apps.", "@/", "./", "../")) \
                and " " in literal.strip():
            hits.add(f"literal: {literal.strip()[:90]}")
    if re.search(r"name=\"gamepad\"|'gamepad'|icon:\s*'gamepad'", text):
        hits.add("icon: gamepad")
    if hits:
        report[rel] = sorted(hits)
import sys
allow = json.loads((Path(__file__).parent / "no_gaming_words_allowlist.json").read_text())
failures = 0
for rel, hits in report.items():
    reviewed = allow.get(rel)
    if reviewed is None or len(hits) > reviewed[0]:
        failures += 1
        print(f"NOT REVIEWED: {rel} ({len(hits)} gaming items, reviewed {reviewed[0] if reviewed else 0})")
        for h in hits[:15]:
            print("   ", h)
if "--list" in sys.argv:
    for rel, hits in report.items():
        print(f"## {rel} ({len(hits)})")
        for h in hits:
            print("   ", h)
print(f"gaming scan: {len(report)} files with gaming items, {failures} not reviewed")
sys.exit(1 if failures else 0)
