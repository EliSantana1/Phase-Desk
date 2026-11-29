#!/usr/bin/env python3
"""Phase Desk Host: Media Foundation hardware encoders are driven directly, one frame at a time.

FFmpeg's Media Foundation wrapper kept feeding the asynchronous Qualcomm encoder before it
collected output, filling an 8-frame queue (about 130 ms per frame). The host now opens the
encoder itself in low-latency mode, collects each frame's packet before sending the next, and
falls back to FFmpeg's wrapper only if that encoder can't open.
"""
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]
src = root / "src"
mf = (src / "platform" / "windows" / "mf_encoder.cpp").read_text()
video = (src / "video.cpp").read_text()

# Low latency is asked for both ways the Media Foundation API offers.
assert "attributes->SetUINT32(low_latency_mode, TRUE);" in mf
assert "set_ui4(codec_api_.Get(), low_latency_mode, 1)" in mf
assert "set_ui4(codec_api_.Get(), b_picture_count, 0);" in mf
# One frame in flight: after ProcessInput the call waits for that frame's packet.
encode = mf[mf.index("bool encode(ID3D11Texture2D *texture"):mf.index("bool set_bitrate(std::uint32_t bitrate_bps) override")]
assert encode.index("wait_for_input()") < encode.index("ProcessInput") < encode.index("wait_for_output(deadline)")
assert "if (this_frame) return true;" in encode
# Frames stay on the GPU.
assert "MFCreateDXGISurfaceBuffer" in mf and "MFT_MESSAGE_SET_D3D_MANAGER" in mf
# The event thread ends through IMFShutdown, which asynchronous encoders implement.
assert "shutdown_->Shutdown();" in mf and "event_thread_.join();" in mf
# Keyframes on request.
assert "set_ui4(codec_api_.Get(), force_key_frame, 1);" in mf

# The mediafoundation encoder uses it, and falls back to FFmpeg's wrapper only if it can't open.
session = video[video.index("std::unique_ptr<avcodec_encode_session_t> make_avcodec_encode_session("):]
session = session[:session.index("std::unique_ptr<nvenc_encode_session_t> make_nvenc_encode_session(")]
native = session.index("native_mf_encoder = make_native_mf_encoder(*encode_device, config, *ctx);")
assert native < session.index("auto status = avcodec_open2(ctx.get(), codec, &options);")
assert "if (native_mf_encoder) {" in session[native:native + 200]
assert "session->mf_encoder = std::move(native_mf_encoder);" in session

encode_avcodec = video[video.index("int encode_avcodec("):video.index("int encode_nvenc(")]
branch = encode_avcodec[encode_avcodec.index("if (session.mf_encoder) {"):encode_avcodec.index("avcodec_send_frame")]
assert "session.mf_encoder->encode(" in branch and "deliver(std::move(packet));" in branch
assert "av_packet->pts = encoded_frame.frame_index;" in branch, "the frame index carries the capture timestamps"
cmake = (root / "cmake" / "compile_definitions" / "windows.cmake").read_text()
assert "src/platform/windows/mf_encoder.cpp" in cmake
print("ok")
