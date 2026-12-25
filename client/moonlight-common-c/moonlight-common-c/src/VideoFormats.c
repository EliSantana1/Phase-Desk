/**
 * @file VideoFormats.c
 * @brief Negotiate modern and legacy video codecs using shared protocol capabilities.
 */
#include "VideoFormats.h"

#include <string.h>

// Set when the negotiated PyroWave host predates the value reservation
static bool pyrowaveLegacyWire;

int LiNormalizeServerCodecModes(int serverCodecModeSupport) {
    if ((serverCodecModeSupport & SCM_MASK_PYROWAVE) == 0 &&
            (serverCodecModeSupport & SCM_PYROWAVE_LEGACY)) {
        const int legacy = serverCodecModeSupport & SCM_MASK_PYROWAVE_LEGACY;

        // Bits 23-26 move to bits 27-30
        serverCodecModeSupport &= ~SCM_MASK_PYROWAVE_LEGACY;
        serverCodecModeSupport |= legacy << 4;
    }
    return serverCodecModeSupport;
}

int chooseVideoFormat(int supportedVideoFormats, int serverCodecModeSupport, const char* sdpPayload) {
    if (sdpPayload == NULL) {
        return 0;
    }

    // PyroWave is only ever requested explicitly by the client, so it takes
    // precedence whenever the host advertises it. Some PyroWave hosts omit the
    // "PYROWAVE/90000" DESCRIBE marker, so the capability bits decide. The one
    // exception is a host whose pre-reservation bits really mean MPEG-2/H.263+:
    // it names those codecs in the DESCRIBE response and never PyroWave.
    if (supportedVideoFormats & VIDEO_FORMAT_MASK_PYROWAVE) {
        const bool legacyWire = (serverCodecModeSupport & SCM_MASK_PYROWAVE) == 0;
        const int modes = LiNormalizeServerCodecModes(serverCodecModeSupport);
        bool advertised = (modes & SCM_PYROWAVE) != 0;

        if (advertised && legacyWire &&
                strstr(sdpPayload, "PYROWAVE/90000") == NULL &&
                strstr(sdpPayload, "x-ss-pyrowave.bitstream") == NULL &&
                (strstr(sdpPayload, "MPV/90000") != NULL || strstr(sdpPayload, "MPEG2/90000") != NULL ||
                 strstr(sdpPayload, "MPEG-2/90000") != NULL || strstr(sdpPayload, "H263-1998/90000") != NULL ||
                 strstr(sdpPayload, "H263-2000/90000") != NULL)) {
            advertised = false;
        }

        if (advertised) {
            pyrowaveLegacyWire = legacyWire;
            if ((modes & SCM_PYROWAVE_HDR10_444) && (supportedVideoFormats & VIDEO_FORMAT_PYROWAVE_HDR10_444)) {
                return VIDEO_FORMAT_PYROWAVE_HDR10_444;
            }
            if ((modes & SCM_PYROWAVE_HDR10) && (supportedVideoFormats & VIDEO_FORMAT_PYROWAVE_HDR10)) {
                return VIDEO_FORMAT_PYROWAVE_HDR10;
            }
            if ((modes & SCM_PYROWAVE_444) && (supportedVideoFormats & VIDEO_FORMAT_PYROWAVE_444)) {
                return VIDEO_FORMAT_PYROWAVE_444;
            }
            return VIDEO_FORMAT_PYROWAVE;
        }
    }

    if (strstr(sdpPayload, "AV1/90000") != NULL) {
        if ((supportedVideoFormats & VIDEO_FORMAT_AV1_HIGH10_444) && (serverCodecModeSupport & SCM_AV1_HIGH10_444)) {
            return VIDEO_FORMAT_AV1_HIGH10_444;
        }
        if ((supportedVideoFormats & VIDEO_FORMAT_AV1_MAIN10) && (serverCodecModeSupport & SCM_AV1_MAIN10)) {
            return VIDEO_FORMAT_AV1_MAIN10;
        }
        if ((supportedVideoFormats & VIDEO_FORMAT_AV1_HIGH8_444) && (serverCodecModeSupport & SCM_AV1_HIGH8_444)) {
            return VIDEO_FORMAT_AV1_HIGH8_444;
        }
        if ((supportedVideoFormats & VIDEO_FORMAT_AV1_MAIN8) &&
                (serverCodecModeSupport == 0 || (serverCodecModeSupport & SCM_AV1_MAIN8))) {
            return VIDEO_FORMAT_AV1_MAIN8;
        }
    }

    // GameStream identifies HEVC support using the VPS prefix in this attribute.
    if (strstr(sdpPayload, "sprop-parameter-sets=AAAAAU") != NULL) {
        if ((supportedVideoFormats & VIDEO_FORMAT_H265_REXT10_444) && (serverCodecModeSupport & SCM_HEVC_REXT10_444)) {
            return VIDEO_FORMAT_H265_REXT10_444;
        }
        if ((supportedVideoFormats & VIDEO_FORMAT_H265_MAIN10) && (serverCodecModeSupport & SCM_HEVC_MAIN10)) {
            return VIDEO_FORMAT_H265_MAIN10;
        }
        if ((supportedVideoFormats & VIDEO_FORMAT_H265_REXT8_444) && (serverCodecModeSupport & SCM_HEVC_REXT8_444)) {
            return VIDEO_FORMAT_H265_REXT8_444;
        }
        if ((supportedVideoFormats & VIDEO_FORMAT_H265) &&
                (serverCodecModeSupport == 0 || (serverCodecModeSupport & SCM_HEVC))) {
            return VIDEO_FORMAT_H265;
        }
    }

    if ((supportedVideoFormats & VIDEO_FORMAT_H264_HIGH8_444) && (serverCodecModeSupport & SCM_H264_HIGH8_444)) {
        return VIDEO_FORMAT_H264_HIGH8_444;
    }
    if ((supportedVideoFormats & VIDEO_FORMAT_H264) &&
            (serverCodecModeSupport == 0 || (serverCodecModeSupport & SCM_H264))) {
        return VIDEO_FORMAT_H264;
    }

    // Legacy codecs are opt-in Sunshine protocol extensions, available to any client.
    if ((supportedVideoFormats & VIDEO_FORMAT_MPEG2) && (serverCodecModeSupport & SCM_MPEG2) &&
            (strstr(sdpPayload, "MPV/90000") != NULL || strstr(sdpPayload, "MPEG2/90000") != NULL ||
             strstr(sdpPayload, "MPEG-2/90000") != NULL)) {
        return VIDEO_FORMAT_MPEG2;
    }
    if ((supportedVideoFormats & VIDEO_FORMAT_H263P) && (serverCodecModeSupport & SCM_H263P) &&
            (strstr(sdpPayload, "H263-1998/90000") != NULL || strstr(sdpPayload, "H263-2000/90000") != NULL)) {
        return VIDEO_FORMAT_H263P;
    }

    return 0;
}

int getVideoBitStreamFormat(int videoFormat) {
    switch (videoFormat) {
        case VIDEO_FORMAT_H264:
        case VIDEO_FORMAT_H264_HIGH8_444:
            return 0;
        case VIDEO_FORMAT_H265:
        case VIDEO_FORMAT_H265_MAIN10:
        case VIDEO_FORMAT_H265_REXT8_444:
        case VIDEO_FORMAT_H265_REXT10_444:
            return 1;
        case VIDEO_FORMAT_AV1_MAIN8:
        case VIDEO_FORMAT_AV1_MAIN10:
        case VIDEO_FORMAT_AV1_HIGH8_444:
        case VIDEO_FORMAT_AV1_HIGH10_444:
            return 2;
        case VIDEO_FORMAT_MPEG2:
            return 3;
        case VIDEO_FORMAT_H263P:
            return 4;
        case VIDEO_FORMAT_PYROWAVE:
        case VIDEO_FORMAT_PYROWAVE_444:
        case VIDEO_FORMAT_PYROWAVE_HDR10:
        case VIDEO_FORMAT_PYROWAVE_HDR10_444:
            return pyrowaveLegacyWire ? 3 : 100;
        default:
            return -1;
    }
}
