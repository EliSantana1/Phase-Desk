/**
 * @file src/platform/windows/mf_encoder.h
 * @brief A Windows Media Foundation hardware video encoder driven directly, one frame at a time.
 *
 * FFmpeg's Media Foundation wrapper keeps feeding an asynchronous hardware encoder new input
 * before it collects finished output, so encoders such as Qualcomm's (ARM64 Windows) fill an
 * 8-frame queue: about 130 ms between a captured frame and its packet. Driving the encoder
 * directly in low-latency mode, with each frame collected before the next is sent, returns a
 * frame in about 7 ms (H.264/HEVC) to 15 ms (AV1) on the same hardware.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11Texture2D;

namespace platf::mf {

  enum class codec_e {
    h264,
    hevc,
    av1,
  };

  // Media Foundation colour values (mfobjects.h), so callers need not include its headers.
  namespace color {
    enum : std::uint32_t {
      primaries_unknown = 0,
      primaries_bt709 = 2,
      primaries_bt470bg = 4,
      primaries_smpte170m = 5,
      primaries_bt2020 = 9,
      transfer_unknown = 0,
      transfer_709 = 5,
      transfer_srgb = 7,
      transfer_2084 = 15,
      matrix_unknown = 0,
      matrix_bt709 = 1,
      matrix_bt601 = 2,
      matrix_bt2020 = 4,
      range_full = 1,
      range_limited = 2,
    };
  }  // namespace color

  struct encoder_config_t {
    codec_e codec;
    int width;
    int height;
    int framerate_num;
    int framerate_den;
    std::uint32_t bitrate_bps;
    /// Frames between keyframes; 0 leaves the encoder's default.
    std::uint32_t gop_size;
    /// Bytes of rate-control buffer; 0 leaves the encoder's default.
    std::uint32_t vbv_bytes;
    /// MF_MT_VIDEO_PRIMARIES / MF_MT_TRANSFER_FUNCTION / MF_MT_YUV_MATRIX / MF_MT_VIDEO_NOMINAL_RANGE.
    std::uint32_t primaries;
    std::uint32_t transfer;
    std::uint32_t matrix;
    std::uint32_t nominal_range;
  };

  struct encoded_frame_t {
    std::vector<std::uint8_t> data;
    std::int64_t frame_index = 0;
    bool keyframe = false;
  };

  class encoder_t {
  public:
    /**
     * Opens the first hardware encoder for the codec on the D3D11 device's adapter.
     * @return nullptr when no hardware encoder accepts the configuration; `error` says why.
     */
    static std::unique_ptr<encoder_t> create(ID3D11Device *device, const encoder_config_t &config, std::string &error);

    virtual ~encoder_t() = default;

    /**
     * Encodes one NV12 texture and collects its packet before returning, so no frame waits
     * behind a later one. Packets from earlier calls that arrive meanwhile are returned too.
     * @param force_keyframe Makes this frame a keyframe.
     * @return false when the encoder failed; the session must be rebuilt.
     */
    virtual bool encode(ID3D11Texture2D *texture, unsigned subresource, std::int64_t frame_index, bool force_keyframe, std::vector<encoded_frame_t> &out) = 0;

    /// Changes the bitrate of the live encoder; false when the encoder refuses.
    virtual bool set_bitrate(std::uint32_t bitrate_bps) = 0;

    /// The encoder's name, for logs.
    virtual const std::string &name() const = 0;
  };
}  // namespace platf::mf
