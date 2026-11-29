#include "sdl.h"

#include <Limelight.h>

SdlAudioRenderer::SdlAudioRenderer()
    : m_AudioDevice(0),
      m_AudioBuffer(nullptr)
{
    SDL_assert(!SDL_WasInit(SDL_INIT_AUDIO));

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_AUDIO) failed: %s",
                     SDL_GetError());
        SDL_assert(SDL_WasInit(SDL_INIT_AUDIO));
    }
}

bool SdlAudioRenderer::prepareForPlayback(const OPUS_MULTISTREAM_CONFIGURATION* opusConfig)
{
    SDL_AudioSpec want, have;

    SDL_zero(want);
    want.freq = opusConfig->sampleRate;
    want.format = AUDIO_F32SYS;
    want.channels = opusConfig->channelCount;

    // On PulseAudio systems, setting a value too small can cause underruns for other
    // applications sharing this output device. We impose a floor of 480 samples (10 ms)
    // to mitigate this issue.
    //
    // Phase Desk: the device takes 2 frames at a time (10 ms at regular 5 ms frames), not 3.
    // Network jitter is absorbed by the queue in front of the device (see submitAudio), so a
    // larger device period only adds delay: every sample waits one period before it plays.
    want.samples = SDL_max(480, opusConfig->samplesPerFrame * 2);

    m_FrameDurationMs = opusConfig->samplesPerFrame / (opusConfig->sampleRate / 1000);
    m_FrameSize = opusConfig->samplesPerFrame *
                  opusConfig->channelCount *
                  getAudioBufferSampleSize();

    m_AudioDevice = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (m_AudioDevice == 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to open audio device: %s",
                     SDL_GetError());
        return false;
    }

    m_AudioBuffer = SDL_malloc(m_FrameSize);
    if (m_AudioBuffer == nullptr) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to allocate audio buffer");
        return false;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Desired audio buffer: %u samples (%u bytes)",
                want.samples,
                want.samples * want.channels * getAudioBufferSampleSize());

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Obtained audio buffer: %u samples (%u bytes)",
                have.samples,
                have.size);

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "SDL audio driver: %s",
                SDL_GetCurrentAudioDriver());

    // Start playback
    SDL_PauseAudioDevice(m_AudioDevice, 0);

    return true;
}

SdlAudioRenderer::~SdlAudioRenderer()
{
    if (m_AudioDevice != 0) {
        // Stop playback
        SDL_PauseAudioDevice(m_AudioDevice, 1);
        SDL_CloseAudioDevice(m_AudioDevice);
    }

    if (m_AudioBuffer != nullptr) {
        SDL_free(m_AudioBuffer);
    }

    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    SDL_assert(!SDL_WasInit(SDL_INIT_AUDIO));
}

void* SdlAudioRenderer::getAudioBuffer(int*)
{
    return m_AudioBuffer;
}

bool SdlAudioRenderer::submitAudio(int bytesWritten)
{
    if (bytesWritten == 0) {
        // Nothing to do
        return true;
    }

    // Phase Desk: record how much audio is waiting ahead of this frame (still to decode, plus
    // queued for the device) so the client's share of audio delay shows in the log.
    {
        const Uint32 pendingMs = LiGetPendingAudioDuration();
        const Uint32 queuedMs = SDL_GetQueuedAudioSize(m_AudioDevice) / m_FrameSize * m_FrameDurationMs;
        const Uint32 waitingMs = pendingMs + queuedMs;
        const Uint32 now = SDL_GetTicks();
        if (m_BufferStatsStartMs == 0) {
            m_BufferStatsStartMs = now;
        }
        m_BufferStatsSumMs += waitingMs;
        m_BufferStatsSamples++;
        m_BufferStatsMaxMs = SDL_max(m_BufferStatsMaxMs, waitingMs);
        m_BufferStatsMinMs = SDL_min(m_BufferStatsMinMs, waitingMs);
        if (pendingMs > 30) {
            m_BufferStatsDropped++;
        }
        if (now - m_BufferStatsStartMs >= 10000) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Audio waiting before playback: min %u ms, average %u ms, max %u ms (%u frames dropped for being late, %u trimmed to cut delay)",
                        m_BufferStatsMinMs,
                        (Uint32) (m_BufferStatsSumMs / SDL_max(m_BufferStatsSamples, 1u)),
                        m_BufferStatsMaxMs,
                        m_BufferStatsDropped,
                        m_TrimmedFrames);
            m_TrimmedFrames = 0;
            m_BufferStatsStartMs = now;
            m_BufferStatsSamples = 0;
            m_BufferStatsSumMs = 0;
            m_BufferStatsMaxMs = 0;
            m_BufferStatsMinMs = UINT32_MAX;
            m_BufferStatsDropped = 0;
        }
    }

    // Don't queue if there's already more than 30 ms of audio data waiting
    // in Moonlight's audio queue.
    if (LiGetPendingAudioDuration() > 30) {
        return true;
    }

    // Phase Desk: audio that stays queued is delay. Audio can pile up in SDL's queue after a
    // stall or a burst of late packets, and with nothing to drain it the extra stays for the
    // rest of the stream. If the queue never fell below the safety margin during the last
    // second, the surplus is trimmed one frame at a time, preferring quiet frames so a trim
    // can't be heard; a loud passage delays a trim by at most 2 seconds.
    if (shouldTrimQueuedAudio(bytesWritten)) {
        return true;
    }

    // Provide backpressure on the queue to ensure too many frames don't build up
    // in SDL's audio queue, but don't wait forever to avoid a deadlock if the
    // audio device fails.
    for (int i = 0; i < 100; i++) {
        // Our device may enter a permanent error status upon removal, so we need
        // to recreate the audio device to pick up the new default audio device.
        if (SDL_GetAudioDeviceStatus(m_AudioDevice) == SDL_AUDIO_STOPPED) {
            return false;
        }

        // Only queue more samples where there is 50 ms or less in SDL's queue
        if (SDL_GetQueuedAudioSize(m_AudioDevice) / m_FrameSize * m_FrameDurationMs <= 50) {
            break;
        }

        SDL_Delay(1);
    }

    if (SDL_QueueAudio(m_AudioDevice, m_AudioBuffer, bytesWritten) < 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to queue audio sample: %s",
                     SDL_GetError());
        return false;
    }

    return true;
}

bool SdlAudioRenderer::shouldTrimQueuedAudio(int bytesWritten)
{
    // Kept queued as a cushion against network jitter: packets can arrive up to ~15 ms
    // apart when a host's audio engine delivers 10 ms at a time.
    constexpr Uint32 kSafetyMarginMs = 10;
    constexpr Uint32 kWindowMs = 1000;
    constexpr Uint32 kTrimIntervalMs = 100;
    constexpr Uint32 kLoudTrimAfterMs = 2000;
    constexpr float kQuietPeak = 0.01f;  // about -40 dBFS

    const Uint32 now = SDL_GetTicks();
    const Uint32 queuedMs = SDL_GetQueuedAudioSize(m_AudioDevice) / m_FrameSize * m_FrameDurationMs;

    if (m_TrimWindowStartMs == 0) {
        m_TrimWindowStartMs = now;
    }
    m_TrimWindowMinQueuedMs = SDL_min(m_TrimWindowMinQueuedMs, queuedMs);
    if (now - m_TrimWindowStartMs >= kWindowMs) {
        m_SurplusMs = m_TrimWindowMinQueuedMs > kSafetyMarginMs ? m_TrimWindowMinQueuedMs - kSafetyMarginMs : 0;
        if (m_SurplusMs < m_FrameDurationMs) {
            m_SurplusMs = 0;
            m_SurplusSinceMs = 0;
        }
        else if (m_SurplusSinceMs == 0) {
            m_SurplusSinceMs = now;
        }
        m_TrimWindowStartMs = now;
        m_TrimWindowMinQueuedMs = UINT32_MAX;
    }

    if (m_SurplusMs < m_FrameDurationMs || now - m_LastTrimMs < kTrimIntervalMs) {
        return false;
    }

    float peak = 0.0f;
    const float* samples = static_cast<const float*>(m_AudioBuffer);
    for (int i = 0; i < bytesWritten / (int)sizeof(float); i++) {
        peak = SDL_max(peak, SDL_fabsf(samples[i]));
    }
    if (peak >= kQuietPeak && now - m_SurplusSinceMs < kLoudTrimAfterMs) {
        return false;
    }

    m_SurplusMs -= m_FrameDurationMs;
    m_LastTrimMs = now;
    m_TrimmedFrames++;
    return true;
}

IAudioRenderer::AudioFormat SdlAudioRenderer::getAudioBufferFormat()
{
    return AudioFormat::Float32NE;
}
