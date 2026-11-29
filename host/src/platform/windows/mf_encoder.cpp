/**
 * @file src/platform/windows/mf_encoder.cpp
 * @brief A Windows Media Foundation hardware video encoder driven directly, one frame at a time.
 */
#include "mf_encoder.h"

#include "src/logging.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include <windows.h>
#include <codecapi.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi.h>
#include <icodecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

using namespace std::literals;
using Microsoft::WRL::ComPtr;

namespace platf::mf {
  namespace {
    // Codec API properties, by GUID, so the build doesn't depend on which of them a given
    // SDK's codecapi.h declares for C++.
    constexpr GUID low_latency_mode {0x9c27891a, 0xed7a, 0x40e1, {0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee}};
    constexpr GUID rate_control_mode {0x1c0608e9, 0x370c, 0x4710, {0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23}};
    constexpr GUID mean_bitrate {0xf7222374, 0x2144, 0x4815, {0xb5, 0x50, 0xa3, 0x7f, 0x8e, 0x12, 0xee, 0x52}};
    constexpr GUID max_bitrate {0x9651eae4, 0x39b9, 0x4ebf, {0x85, 0xef, 0xd7, 0xf4, 0x44, 0xec, 0x74, 0x65}};
    constexpr GUID buffer_size {0x0db96574, 0xb6a4, 0x4c8b, {0x81, 0x06, 0x37, 0x73, 0xde, 0x03, 0x10, 0xcd}};
    constexpr GUID gop_size {0x95f31b26, 0x95a4, 0x41aa, {0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1}};
    constexpr GUID b_picture_count {0x8d390aac, 0xdc5c, 0x4200, {0xb5, 0x7f, 0x81, 0x4d, 0x04, 0xba, 0xba, 0xb2}};
    constexpr GUID scenario_info {0xb28a6e64, 0x3ff9, 0x446a, {0x8a, 0x4b, 0x0d, 0x7a, 0x53, 0x41, 0x32, 0x36}};
    constexpr GUID force_key_frame {0x398c1b98, 0x8353, 0x475a, {0x9e, 0xf2, 0x8f, 0x26, 0x5d, 0x26, 0x03, 0x45}};
    constexpr GUID cabac_enable {0xee6cad62, 0xd305, 0x4248, {0xa5, 0x0e, 0xe1, 0xb2, 0x55, 0xf7, 0xca, 0xf8}};
    // MFT_ENUM_ADAPTER_LUID, and MFTEnum2 (Windows 10 1703), which older SDK headers lack.
    constexpr GUID enum_adapter_luid {0x1d39518c, 0xe220, 0x4da8, {0xa0, 0x7f, 0xba, 0x17, 0x25, 0x52, 0xd6, 0xb1}};
    using mft_enum2_t = HRESULT(WINAPI *)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *, IMFAttributes *, IMFActivate ***, UINT32 *);
    constexpr std::uint32_t rate_control_cbr = 0;
    constexpr std::uint32_t scenario_display_remoting = 1;
    constexpr std::uint32_t h264_profile_high = 100;
    // MFVideoFormat_AV1 ('AV01'), declared here for SDKs that predate it.
    constexpr GUID video_format_av1 {0x31305641, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

    // The longest a frame may take: a hardware encoder that holds one longer has failed.
    constexpr auto input_wait = 250ms;
    constexpr auto output_wait = 250ms;

    std::string hr_text(HRESULT hr) {
      char text[16];
      std::snprintf(text, sizeof(text), "0x%08lx", static_cast<unsigned long>(hr));
      return text;
    }

    bool set_ui4(ICodecAPI *api, const GUID &property, std::uint32_t value) {
      VARIANT v;
      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = value;
      return SUCCEEDED(api->SetValue(&property, &v));
    }

    bool set_bool(ICodecAPI *api, const GUID &property, bool value) {
      VARIANT v;
      VariantInit(&v);
      v.vt = VT_BOOL;
      v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
      return SUCCEEDED(api->SetValue(&property, &v));
    }

    HRESULT set_size(IMFAttributes *attributes, const GUID &key, std::uint32_t high, std::uint32_t low) {
      return attributes->SetUINT64(key, (static_cast<std::uint64_t>(high) << 32) | low);
    }

    const GUID &subtype_of(codec_e codec) {
      switch (codec) {
        case codec_e::hevc:
          return MFVideoFormat_HEVC;
        case codec_e::av1:
          return video_format_av1;
        case codec_e::h264:
        default:
          return MFVideoFormat_H264;
      }
    }

    const char *codec_name(codec_e codec) {
      return codec == codec_e::hevc ? "HEVC" : codec == codec_e::av1 ? "AV1" : "H.264";
    }

    class mf_encoder_t final: public encoder_t {
    public:
      ~mf_encoder_t() override {
        if (transform_) {
          transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        // Asynchronous MFTs implement IMFShutdown; shutting down ends the blocking event wait.
        {
          std::lock_guard lock {events_mutex_};
          stopping_ = true;
        }
        if (shutdown_) {
          shutdown_->Shutdown();
        }
        events_cv_.notify_all();
        if (event_thread_.joinable()) {
          event_thread_.join();
        }
        codec_api_.Reset();
        events_.Reset();
        shutdown_.Reset();
        transform_.Reset();
        device_manager_.Reset();
        if (mf_started_) {
          MFShutdown();
        }
      }

      bool open(ID3D11Device *device, const encoder_config_t &config, std::string &error) {
        config_ = config;
        // Media Foundation needs COM on this thread; the encode thread keeps it for its life.
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
          error = "Media Foundation could not start";
          return false;
        }
        mf_started_ = true;

        // The encoder reads textures this device's immediate context also writes; let the
        // runtime serialize the two.
        ComPtr<ID3D11DeviceContext> immediate;
        device->GetImmediateContext(&immediate);
        ComPtr<ID3D11Multithread> multithread;
        if (immediate && SUCCEEDED(immediate.As(&multithread))) {
          multithread->SetMultithreadProtected(TRUE);
        }

        if (!activate_transform(device, error)) return false;

        ComPtr<IMFAttributes> attributes;
        if (FAILED(transform_->GetAttributes(&attributes))) {
          error = "the encoder has no attributes";
          return false;
        }
        UINT32 is_async = FALSE;
        attributes->GetUINT32(MF_TRANSFORM_ASYNC, &is_async);
        if (!is_async) {
          error = "the hardware encoder is not asynchronous";
          return false;
        }
        attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
        attributes->SetUINT32(low_latency_mode, TRUE);
        if (FAILED(transform_.As(&events_)) || FAILED(transform_.As(&shutdown_))) {
          error = "the encoder has no event or shutdown interface";
          return false;
        }
        transform_.As(&codec_api_);

        UINT reset_token = 0;
        if (FAILED(MFCreateDXGIDeviceManager(&reset_token, &device_manager_)) ||
            FAILED(device_manager_->ResetDevice(device, reset_token))) {
          error = "could not share the D3D11 device with the encoder";
          return false;
        }
        if (auto hr = transform_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(device_manager_.Get())); FAILED(hr)) {
          error = "the encoder refused the D3D11 device (" + hr_text(hr) + ')';
          return false;
        }

        // Several codec properties must be set before the output type.
        if (codec_api_) {
          set_ui4(codec_api_.Get(), rate_control_mode, rate_control_cbr);
          set_ui4(codec_api_.Get(), mean_bitrate, config.bitrate_bps);
          set_ui4(codec_api_.Get(), max_bitrate, config.bitrate_bps);
          if (config.vbv_bytes) set_ui4(codec_api_.Get(), buffer_size, config.vbv_bytes);
          if (config.gop_size) set_ui4(codec_api_.Get(), gop_size, config.gop_size);
          set_ui4(codec_api_.Get(), b_picture_count, 0);
          set_ui4(codec_api_.Get(), scenario_info, scenario_display_remoting);
          if (config.codec == codec_e::h264) set_bool(codec_api_.Get(), cabac_enable, true);
          low_latency_ = set_ui4(codec_api_.Get(), low_latency_mode, 1);
        }

        if (!set_output_type(error) || !set_input_type(error)) return false;

        if (codec_api_) {
          // Some encoders take these only once the types are set.
          set_ui4(codec_api_.Get(), mean_bitrate, config.bitrate_bps);
          if (!low_latency_) low_latency_ = set_ui4(codec_api_.Get(), low_latency_mode, 1);
        }

        event_thread_ = std::thread {[this]() { read_events(); }};
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        frame_duration_ = 10'000'000LL * config.framerate_den / std::max(1, config.framerate_num);

        BOOST_LOG(info) << "Media Foundation encoder [" << name_ << "]: " << codec_name(config.codec) << ' '
                        << config.width << 'x' << config.height << ", low-latency mode "
                        << (low_latency_ ? "on" : "unavailable") << ", one frame in flight";
        return true;
      }

      bool encode(ID3D11Texture2D *texture, unsigned subresource, std::int64_t frame_index, bool force_keyframe, std::vector<encoded_frame_t> &out) override {
        if (!wait_for_input()) {
          BOOST_LOG(error) << "Media Foundation encoder [" << name_ << "] did not ask for a frame within "
                           << std::chrono::duration_cast<std::chrono::milliseconds>(input_wait).count() << " ms";
          return false;
        }

        ComPtr<IMFMediaBuffer> buffer;
        if (auto hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), texture, subresource, FALSE, &buffer); FAILED(hr)) {
          BOOST_LOG(error) << "Media Foundation encoder: could not wrap the frame (" << hr_text(hr) << ')';
          return false;
        }
        DWORD length = 0;
        buffer->GetMaxLength(&length);
        buffer->SetCurrentLength(length);
        ComPtr<IMFSample> sample;
        if (FAILED(MFCreateSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get()))) {
          BOOST_LOG(error) << "Media Foundation encoder: could not create a sample";
          return false;
        }
        sample->SetSampleTime(frame_index * frame_duration_);
        sample->SetSampleDuration(frame_duration_);
        if (force_keyframe && codec_api_) {
          set_ui4(codec_api_.Get(), force_key_frame, 1);
        }

        if (auto hr = transform_->ProcessInput(0, sample.Get(), 0); FAILED(hr)) {
          BOOST_LOG(error) << "Media Foundation encoder: the frame was refused (" << hr_text(hr) << ')';
          return false;
        }
        {
          std::lock_guard lock {events_mutex_};
          --need_input_;
        }

        // Collect this frame's packet before returning, so it never waits behind a later frame.
        const auto deadline = std::chrono::steady_clock::now() + output_wait;
        while (true) {
          if (!wait_for_output(deadline)) {
            BOOST_LOG(warning) << "Media Foundation encoder [" << name_ << "]: frame " << frame_index
                               << " was not ready within "
                               << std::chrono::duration_cast<std::chrono::milliseconds>(output_wait).count()
                               << " ms; it will be sent with a later frame";
            return !failed_;
          }
          encoded_frame_t frame;
          const auto got = collect_output(frame);
          if (got < 0) return false;
          if (got == 0) continue;
          const bool this_frame = frame.frame_index >= frame_index;
          out.emplace_back(std::move(frame));
          if (this_frame) return true;
        }
      }

      bool set_bitrate(std::uint32_t bitrate_bps) override {
        if (!codec_api_ || !set_ui4(codec_api_.Get(), mean_bitrate, bitrate_bps)) return false;
        set_ui4(codec_api_.Get(), max_bitrate, bitrate_bps);
        config_.bitrate_bps = bitrate_bps;
        return true;
      }

      const std::string &name() const override {
        return name_;
      }

    private:
      bool activate_transform(ID3D11Device *device, std::string &error) {
        MFT_REGISTER_TYPE_INFO output {MFMediaType_Video, subtype_of(config_.codec)};
        IMFActivate **activates = nullptr;
        UINT32 count = 0;

        // Prefer the encoder on the adapter that holds the frames.
        ComPtr<IDXGIDevice> dxgi_device;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC adapter_desc {};
        ComPtr<IMFAttributes> enum_attributes;
        if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))) && SUCCEEDED(dxgi_device->GetAdapter(&adapter)) &&
            SUCCEEDED(adapter->GetDesc(&adapter_desc)) && SUCCEEDED(MFCreateAttributes(&enum_attributes, 1))) {
          enum_attributes->SetBlob(enum_adapter_luid, reinterpret_cast<const UINT8 *>(&adapter_desc.AdapterLuid), sizeof(adapter_desc.AdapterLuid));
          if (auto mfplat = GetModuleHandleW(L"mfplat.dll")) {
            if (auto mft_enum2 = reinterpret_cast<mft_enum2_t>(reinterpret_cast<void *>(GetProcAddress(mfplat, "MFTEnum2")))) {
              mft_enum2(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &output, enum_attributes.Get(), &activates, &count);
            }
          }
        }
        if (!count) {
          MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &output, &activates, &count);
        }
        if (!count) {
          error = std::string {"no hardware "} + codec_name(config_.codec) + " encoder";
          return false;
        }
        HRESULT hr = E_FAIL;
        for (UINT32 i = 0; i < count && FAILED(hr); ++i) {
          hr = activates[i]->ActivateObject(IID_PPV_ARGS(&transform_));
          if (SUCCEEDED(hr)) {
            WCHAR *friendly = nullptr;
            UINT32 length = 0;
            if (SUCCEEDED(activates[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &friendly, &length))) {
              name_.assign(friendly, friendly + length);
              CoTaskMemFree(friendly);
            }
          }
        }
        for (UINT32 i = 0; i < count; ++i) activates[i]->Release();
        CoTaskMemFree(activates);
        if (FAILED(hr)) {
          error = "the hardware encoder could not be opened (" + hr_text(hr) + ')';
          return false;
        }
        if (name_.empty()) name_ = "hardware encoder";
        return true;
      }

      bool set_output_type(std::string &error) {
        ComPtr<IMFMediaType> type;
        MFCreateMediaType(&type);
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, subtype_of(config_.codec));
        set_size(type.Get(), MF_MT_FRAME_SIZE, config_.width, config_.height);
        set_size(type.Get(), MF_MT_FRAME_RATE, config_.framerate_num, config_.framerate_den);
        set_size(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        type->SetUINT32(MF_MT_AVG_BITRATE, config_.bitrate_bps);
        if (config_.codec == codec_e::h264) type->SetUINT32(MF_MT_MPEG2_PROFILE, h264_profile_high);
        type->SetUINT32(MF_MT_VIDEO_PRIMARIES, config_.primaries);
        type->SetUINT32(MF_MT_TRANSFER_FUNCTION, config_.transfer);
        type->SetUINT32(MF_MT_YUV_MATRIX, config_.matrix);
        type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, config_.nominal_range);
        if (auto hr = transform_->SetOutputType(0, type.Get(), 0); FAILED(hr)) {
          error = "the encoder refused " + std::to_string(config_.width) + 'x' + std::to_string(config_.height) + '@' +
                  std::to_string(config_.framerate_num / std::max(1, config_.framerate_den)) + " (" + hr_text(hr) + ')';
          return false;
        }
        return true;
      }

      bool set_input_type(std::string &error) {
        // Use the encoder's own NV12 type, sized to the stream.
        for (DWORD i = 0;; ++i) {
          ComPtr<IMFMediaType> type;
          if (FAILED(transform_->GetInputAvailableType(0, i, &type))) break;
          GUID subtype {};
          type->GetGUID(MF_MT_SUBTYPE, &subtype);
          if (subtype != MFVideoFormat_NV12) continue;
          set_size(type.Get(), MF_MT_FRAME_SIZE, config_.width, config_.height);
          set_size(type.Get(), MF_MT_FRAME_RATE, config_.framerate_num, config_.framerate_den);
          type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
          type->SetUINT32(MF_MT_VIDEO_PRIMARIES, config_.primaries);
          type->SetUINT32(MF_MT_TRANSFER_FUNCTION, config_.transfer);
          type->SetUINT32(MF_MT_YUV_MATRIX, config_.matrix);
          type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, config_.nominal_range);
          if (SUCCEEDED(transform_->SetInputType(0, type.Get(), 0))) return true;
        }
        error = "the encoder takes no NV12 input of this size";
        return false;
      }

      void read_events() {
        while (true) {
          ComPtr<IMFMediaEvent> event;
          const auto hr = events_->GetEvent(0, &event);
          std::lock_guard lock {events_mutex_};
          if (FAILED(hr)) {
            if (!stopping_) {
              BOOST_LOG(error) << "Media Foundation encoder: event wait failed (" << hr_text(hr) << ')';
              failed_ = true;
            }
            events_cv_.notify_all();
            return;
          }
          MediaEventType type = MEUnknown;
          event->GetType(&type);
          HRESULT status = S_OK;
          event->GetStatus(&status);
          if (FAILED(status) || type == MEError) {
            BOOST_LOG(error) << "Media Foundation encoder reported an error (" << hr_text(status) << ')';
            failed_ = true;
          } else if (type == METransformNeedInput) {
            ++need_input_;
          } else if (type == METransformHaveOutput) {
            ++have_output_;
          }
          events_cv_.notify_all();
          if (stopping_) return;
        }
      }

      bool wait_for_input() {
        std::unique_lock lock {events_mutex_};
        return events_cv_.wait_for(lock, input_wait, [this]() { return need_input_ > 0 || failed_ || stopping_; }) &&
               need_input_ > 0 && !failed_;
      }

      bool wait_for_output(std::chrono::steady_clock::time_point deadline) {
        std::unique_lock lock {events_mutex_};
        return events_cv_.wait_until(lock, deadline, [this]() { return have_output_ > 0 || failed_ || stopping_; }) &&
               have_output_ > 0 && !failed_;
      }

      /// @return 1 with a packet, 0 when the event carried none, -1 on failure.
      int collect_output(encoded_frame_t &frame) {
        {
          std::lock_guard lock {events_mutex_};
          --have_output_;
        }
        MFT_OUTPUT_STREAM_INFO info {};
        transform_->GetOutputStreamInfo(0, &info);
        MFT_OUTPUT_DATA_BUFFER output {};
        ComPtr<IMFSample> provided;
        if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
          ComPtr<IMFMediaBuffer> buffer;
          if (FAILED(MFCreateSample(&provided)) || FAILED(MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, 1 << 20), &buffer)) ||
              FAILED(provided->AddBuffer(buffer.Get()))) {
            return -1;
          }
          output.pSample = provided.Get();
        }
        DWORD status = 0;
        auto hr = transform_->ProcessOutput(0, 1, &output, &status);
        if (output.pEvents) output.pEvents->Release();
        ComPtr<IMFSample> sample;
        if (output.pSample) {
          sample = output.pSample;
          if (!provided) output.pSample->Release();  // the encoder's own sample: ours now via ComPtr
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return 0;
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
          ComPtr<IMFMediaType> type;
          if (SUCCEEDED(transform_->GetOutputAvailableType(0, 0, &type)) && SUCCEEDED(transform_->SetOutputType(0, type.Get(), 0))) {
            return 0;
          }
          BOOST_LOG(error) << "Media Foundation encoder: could not follow its output format change";
          return -1;
        }
        if (FAILED(hr) || !sample) {
          BOOST_LOG(error) << "Media Foundation encoder: no packet (" << hr_text(hr) << ')';
          return -1;
        }

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous))) return -1;
        BYTE *data = nullptr;
        DWORD size = 0;
        if (FAILED(contiguous->Lock(&data, nullptr, &size))) return -1;
        frame.data.assign(data, data + size);
        contiguous->Unlock();
        LONGLONG time = 0;
        sample->GetSampleTime(&time);
        frame.frame_index = frame_duration_ ? (time + frame_duration_ / 2) / frame_duration_ : 0;
        UINT32 clean_point = FALSE;
        sample->GetUINT32(MFSampleExtension_CleanPoint, &clean_point);
        frame.keyframe = clean_point != FALSE;
        return frame.data.empty() ? 0 : 1;
      }

      encoder_config_t config_ {};
      std::string name_;
      ComPtr<IMFTransform> transform_;
      ComPtr<IMFMediaEventGenerator> events_;
      ComPtr<IMFShutdown> shutdown_;
      ComPtr<ICodecAPI> codec_api_;
      ComPtr<IMFDXGIDeviceManager> device_manager_;
      bool mf_started_ = false;
      bool low_latency_ = false;
      LONGLONG frame_duration_ = 0;

      std::thread event_thread_;
      std::mutex events_mutex_;
      std::condition_variable events_cv_;
      int need_input_ = 0;
      int have_output_ = 0;
      bool failed_ = false;
      bool stopping_ = false;
    };
  }  // namespace

  std::unique_ptr<encoder_t> encoder_t::create(ID3D11Device *device, const encoder_config_t &config, std::string &error) {
    auto encoder = std::make_unique<mf_encoder_t>();
    if (!encoder->open(device, config, error)) return nullptr;
    return encoder;
  }
}  // namespace platf::mf
