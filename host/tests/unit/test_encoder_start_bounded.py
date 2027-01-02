#!/usr/bin/env python3
"""Phase Desk Host: an encoder that can't start for a stream ends it after 3 attempts.

An encoder can pass the startup check at 1080p and still refuse a stream's resolution,
frame rate or codec (the Qualcomm AV1 encoder on ARM64 Windows does at 2880x1800@120).
Retrying forever kept the client connected to a black picture; the stream must end so the
client can report it or ask for a simpler codec. This holds for every encoder, and the client
is told why: the stream ends with the encoder-failure reason (0x800e9403), not a bare
disconnect. A hardware encoder first hands the stream to another hardware encoder, then
to the software encoder (test_encoder_fallback.py).
"""
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
video = (root / "src" / "video.cpp").read_text()
start = video.index("if (encode_result == encode_run_result_e::initialization_failed) {")
end = video.index("if (encode_result == encode_run_result_e::temporarily_busy) {", start)
branch = video[start:end]
assert "++consecutive_encoder_initialization_failures;" in branch
assert "consecutive_encoder_initialization_failures >= 3" in branch
assert branch.count("continue;") == 1, "only the bounded retry may continue"
assert "return result;" in branch
# The bounded retry is not limited to one vendor's encoders.
counter = branch.index("++consecutive_encoder_initialization_failures;")
assert "#ifdef" not in branch[counter - 400:counter].split("#endif")[-1], "the attempt counter must apply to every encoder"
assert "consecutive_encoder_initialization_failures = 0;" in video[end:end + 4000], "a stream that starts resets the count"
assert "mail->event<bool>(mail::encoder_start_failed)->raise(true);" in branch
stream = (root / "src" / "stream.cpp").read_text()
assert "constexpr std::uint32_t encoder_failed_reason = 0x800e9403;" in stream
video_thread = stream[stream.index("void videoThread(session_t *session, video::config_t capture_config) {"):]
video_thread = video_thread[:video_thread.index("void audioThread")]
assert "session->encoder_start_failed.store(true" in video_thread
stopping = stream.index("              if (encoder_failed) {")
assert "send_termination(session, encoder_failed_reason);" in stream[stopping:stopping + 300]
assert "const bool encoder_failed = session->encoder_start_failed.load(std::memory_order_acquire) ||" in stream
assert "MAIL(encoder_start_failed);" in (root / "src" / "globals.h").read_text()
print("ok")
