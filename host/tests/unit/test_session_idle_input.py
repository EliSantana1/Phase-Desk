#!/usr/bin/env python3
"""Phase Desk Host: all client input restarts the session idle time.

The idle timeout must only end a session nobody is using. Input arrives on the
plain and on the encrypted control path; both hand it to input::passthrough,
which restarts the idle time first, before any permission or packet check.
"""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
src = root / "src"

input_cpp = (src / "input.cpp").read_text()
signature = ("void passthrough(std::shared_ptr<input_t> &input, std::vector<std::uint8_t> &&input_data, "
             "const crypto::PERM &permission) {")
start = input_cpp.index(signature) + len(signature)
first_statement = re.search(r"\S[^;]*;", re.sub(r"//[^\n]*", "", input_cpp[start:])).group(0)
assert first_statement == "session_idle::touch();", f"passthrough must restart the idle time first, found: {first_statement}"

# Every place that hands client input to the host goes through that function.
for path in src.rglob("*.cpp"):
    text = path.read_text(errors="replace")
    for call in re.findall(r"input::passthrough\(([^;]*)\);", text):
        depth, args = 0, 1
        for char in call:
            depth += char in "([{"
            depth -= char in ")]}"
            args += char == "," and depth == 0
        assert args == 3, f"{path.relative_to(root)}: input reaches the host without the idle restart: {call}"

stream = (src / "stream.cpp").read_text()
assert stream.count("input::passthrough(") >= 2, "both the plain and the encrypted input paths must use input::passthrough"
print("PASS: all client input restarts the session idle time")
