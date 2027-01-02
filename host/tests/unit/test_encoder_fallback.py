#!/usr/bin/env python3
"""Phase Desk Host: a stream the encoder can't start moves to another encoder; software is last.

The software encoder runs on the processor, is slow and encodes H.264 only, so a stream reaches
it only when no hardware encoder can take it: first the hardware encoders after the failed one
in probe order (Linux: native and FFmpeg NVENC, Vulkan, VA-API), each validated for the stream's
codec, HDR and chroma. The stream ends only when no encoder can take it, and the client is told
the encoder failed. Streams are also encoded no larger than the display they capture.

The startup probe keeps Vulkan ahead of VA-API, but takes VA-API on the same GPU when it offers
everything Vulkan does and more (a codec, or HDR, that the Vulkan driver lacks).
"""
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
video = (root / "src" / "video.cpp").read_text()

body = video[video.index("capture_async_result_t capture_async("):video.index("    void continue_on_another_encoder(")]
body = body[:body.index("  namespace {")]
# Every ending of the capture returns the result the caller reads.
assert "return;" not in body, "capture_async must report whether another encoder takes over"
# The shared producer captures in chosen_encoder's memory type; a stream on an encoder with
# another one (software, another GPU's encoder on Linux) gets its own. Windows hardware
# encoders all capture through DXGI and keep sharing it (one duplication per output).
assert "private_source || captures_apart_from_active(encoder_override)" in body
apart = video[video.index("    bool captures_apart_from_active(const encoder_t *encoder) {"):][:400]
assert "encoder->platform_formats->dev_type != active->platform_formats->dev_type;" in apart
assert "start_capture_async_with(ctx, encoder_override)" in body
# Moving to another encoder keeps the session alive.
guard = body[body.index("auto lg = util::fail_guard"):]
guard = guard[:guard.index("});")]
assert "if (!result.fallback)" in guard and "shutdown_event->raise(true);" in guard
# Start failures hand over; a runtime picture-identity loss on NVENC still ends the stream.
assert body.count("if (hand_off(") >= 7
nvenc_identity = body[body.index("NvEnc: ending stream after output picture identity failure"):]
assert "hand_off" not in nvenc_identity[:120]
branch = body[body.index("if (encode_result == encode_run_result_e::initialization_failed) {"):]
branch = branch[:branch.index("if (encode_result == encode_run_result_e::temporarily_busy) {")]
fallback = branch.index("if (hand_off(session_encoder)) return result;")
assert fallback < branch.index("mail->event<bool>(mail::encoder_start_failed)->raise(true);")
# The software encoder, the last resort, never hands off.
assert "if (encoder_override == &software) {\n        return false;" in body
assert "result.failed_encoder = &failed;" in body
# Encoded no larger than the display, except PyroWave.
assert "if (config.videoFormat != 3) {\n        const auto encode_size = fit_encode_size_to_display(requested_size.width, requested_size.height, display->width, display->height);" in body

capture = video[video.index("  void capture(\n"):]
capture = capture[:capture.index("enum validate_flag_e")]
assert "if (hardware.fallback) {" in capture
assert "continue_on_another_encoder(std::move(mail), config, channel_data, *hardware.failed_encoder, hardware.next_frame_nr);" in capture

move = video[video.index("    void continue_on_another_encoder("):]
move = move[:move.index("  }  // namespace")]
# Hardware encoders first, each with its own capture; software only after them.
hardware = move.index("while (const auto *next = next_hardware_encoder(*failed, config)) {")
assert "capture_async(mail, config, channel_data, next, next_frame_nr, true);" in move
soft = move.index("if (software_encodes(config) && software_fallback_available()) {")
assert hardware < soft
assert "capture_async(std::move(mail), config, channel_data, &software, next_frame_nr);" in move
ending = move[move.index("No encoder can take this stream"):]
assert "mail->event<bool>(mail::encoder_start_failed)->raise(true);" in ending
assert "mail->event<bool>(mail::shutdown)->raise(true);" in ending

nxt = video[video.index("  const encoder_t *next_hardware_encoder(const encoder_t &failed, const config_t &config) {"):]
nxt = nxt[:nxt.index("\n  }\n")]
assert "if (*pos != &software && hardware_encoder_takes_stream(**pos, config, failed.name, display_name)) {" in nxt
# An explicit native NVENC choice allows no other implementation.
assert "encoder_selection_policy(config::video.encoder).fail_closed" in nxt

takes = video[video.index("  bool hardware_encoder_takes_stream(encoder_t &candidate, const config_t &config, std::string_view instead_of, const std::string &display_name) {"):]
takes = takes[:takes.index("\n  }\n")]
assert "std::lock_guard<std::mutex> lock(encoder_probe_mutex);" in takes
assert "validate_encoder(candidate, false, std::nullopt, nullptr, validation_display)" in takes
# The client's decoder is set up for this codec, HDR and chroma.
assert "!codec[encoder_t::PASSED]" in takes and "!codec[encoder_t::DYNAMIC_RANGE]" in takes and "!codec[encoder_t::YUV444]" in takes

# Linux: a stream whose display the active encoder can't capture (KMS lists for an encoder
# only the displays its GPU can import) takes the first encoder that lists it and can take it.
own = video[video.index("    encoder_t *encoder_for_stream_display(const config_t &config) {"):]
own = own[:own.index("    void continue_on_another_encoder(")]
linux = own[own.index("#elif defined(__linux__)"):]
assert "platf::display_names(encoder.platform_formats->dev_type)" in linux
assert "if (lists_display(*active)) {\n        return nullptr;" in linux
assert "!lists_display(*candidate) || !hardware_encoder_takes_stream(*candidate, config, active->name, wanted)" in linux
assert "nvenc_policy.fail_closed" in linux and "candidate == &software" in linux

check = video[video.index("bool software_fallback_available() {"):]
check = check[:check.index("\n  }\n")]
assert "std::lock_guard<std::mutex> lock(encoder_probe_mutex);" in check
assert "validate_encoder(software, false" in check
assert "bool software_encodes(const config_t &config) {\n    if (config.videoFormat != 0) {" in video

probe = video[video.index("  static std::optional<int> probe_encoders_impl(safe::signal_t *shutdown) {"):]
probe = probe[:probe.index("Unable to initialize a working video encoder during startup.")]
vk = probe[probe.index("if (new_encoder == &vulkan && config::video.encoder.empty() &&"):]
# VA-API is checked only when Vulkan lacks something VA-API could have, and taken only when it
# offers everything Vulkan does and more.
assert "encoder_could_offer(vaapi) & ~vulkan_offers" in vk
assert "validate_probe_encoder(vaapi, false)" in vk
assert "(vaapi_offers & vulkan_offers) == vulkan_offers && vaapi_offers != vulkan_offers" in vk
assert "new_encoder = &vaapi;" in vk
# Vulkan stays first in the probe order.
order = video[video.index("static const std::vector<encoder_t *> encoders {"):]
assert order.index("&vulkan,") < order.index("&vaapi,") < order.index("&software")

stream = (root / "src" / "stream.cpp").read_text()
assert "session->encoder_start_failed_event && session->encoder_start_failed_event->peek()" in stream
assert "session->encoder_start_failed_event = mail->event<bool>(mail::encoder_start_failed);" in stream
print("ok")
