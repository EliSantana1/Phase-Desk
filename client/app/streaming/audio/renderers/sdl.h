#pragma once

#include "renderer.h"
#include "SDL_compat.h"

class SdlAudioRenderer : public IAudioRenderer
{
public:
    SdlAudioRenderer();

    virtual ~SdlAudioRenderer();

    virtual bool prepareForPlayback(const OPUS_MULTISTREAM_CONFIGURATION* opusConfig);

    virtual void* getAudioBuffer(int* size);

    virtual bool submitAudio(int bytesWritten);

    virtual AudioFormat getAudioBufferFormat();

private:
    SDL_AudioDeviceID m_AudioDevice;
    void* m_AudioBuffer;
    Uint32 m_FrameSize;
    Uint32 m_FrameDurationMs;

    // Phase Desk: how much audio waits before playback, logged every 10 seconds.
    Uint32 m_BufferStatsStartMs = 0;
    Uint32 m_BufferStatsSamples = 0;
    Uint64 m_BufferStatsSumMs = 0;
    Uint32 m_BufferStatsMaxMs = 0;
    Uint32 m_BufferStatsMinMs = UINT32_MAX;
    Uint32 m_BufferStatsDropped = 0;

    // Phase Desk: trimming audio that stays queued beyond a small safety margin.
    bool shouldTrimQueuedAudio(int bytesWritten);
    Uint32 m_TrimWindowStartMs = 0;
    Uint32 m_TrimWindowMinQueuedMs = UINT32_MAX;
    Uint32 m_SurplusMs = 0;
    Uint32 m_SurplusSinceMs = 0;
    Uint32 m_LastTrimMs = 0;
    Uint32 m_TrimmedFrames = 0;
};
