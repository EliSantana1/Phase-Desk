#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

/**
 * The codec Automatic uses for each host, found by watching real streams (11.0.0).
 *
 * The newest codec both sides handle in hardware is not always the right one: a host whose
 * encoder needs more than the frame time for it delivers late, uneven frames. An ARM64
 * tablet host (Qualcomm encoder) streaming to a 2880x1800 laptop, 120 FPS, 29/11/2026: AV1 took 8.4-9.8 ms
 * per frame on the host in every 20 s of the stream (a frame lasts 8.33 ms at 120 FPS) and
 * 8.81% of the frames were dropped to hold the cadence; HEVC took 6.8-7.3 ms and dropped 0.10%.
 *
 * So the first stream from a host on this client tests it: the stream starts in the newest
 * codec, and once the picture has been busy for a few seconds the host's time per frame and
 * the frames that came too late decide. A codec that is too slow is written down and the
 * stream reconnects in the next one (AV1, then HEVC, then H.264); the first that keeps up is
 * kept for that host from then on. A codec picked in Settings or a profile is never tested
 * or changed: only Automatic reads this.
 *
 * Measured with the host's own per-frame time, which Sunshine-based hosts put in each video
 * frame, so no host change is needed; a host that sends none is not tested and keeps the
 * usual Automatic order. There is no way to make the host encode a real
 * desktop without streaming it: its probe frames are blank, and a blank frame encodes much
 * faster than a desktop in use (that tablet host, HEVC: 3.4 ms at the least, 6.4 ms on average).
 *
 * Kept in its own QSettings group, by host uuid, rather than with the host list: a stream can
 * run in a session window — a process of its own — and the main window rewrites the whole
 * host list from its own copy whenever anything about a host changes, which would put back
 * the record from before the test.
 */
namespace CodecTest {

// A Desktop session and one on a display the host makes for it are tested apart: on a laptop
// with two GPUs they are encoded by different GPUs (for example the Radeon of the screen, and an
// RTX 2060 for virtual displays).
enum class Kind { Desktop, Virtual };

enum Codec { AV1 = 0, HEVC = 1, H264 = 2, CodecCount = 3 };

// Records kept per host and kind of display, one per kind of stream.
constexpr int kMaxRecords = 6;

struct Trial {
    bool measured = false;
    bool keepsUp = false;
    double hostMs = 0;    // the host's average time per frame while the picture was busy
    double latePct = 0;   // frames dropped to hold the cadence in the same time, percent
};

struct Record {
    // The stream the test ran on.
    int width = 0;
    int height = 0;
    int fps = 0;
    bool tenBit = false;      // HDR
    bool yuv444 = false;
    int hostCodecModes = 0;   // what the host listed (a new GPU or driver usually changes it)
    QString hostGpu;          // the host's GPU, when it names one
    int choice = -1;          // the Codec in use from now on; -1 while the test goes on
    QDateTime decidedAt;
    QDateTime writtenAt;      // the oldest is dropped past kMaxRecords
    Trial trials[CodecCount];

    bool isEmpty() const;
    // Back to untested, keeping what the stream and the hardware are.
    void clearResults();
};

QString codecName(int codec);
// AV1, HEVC or H.264 for a VIDEO_FORMAT_* value; -1 for anything else (PyroWave).
int codecOfFormat(int videoFormat);

// The record for a stream of this size, frame rate and kind of picture (HDR, 4:4:4): the one
// tested at the closest number of pixels per second, if one is within a quarter of it. The
// host does about that much work per frame time whatever the shape, and keeping one record
// per kind of stream means a client that streams to its own screen one day and a TV the next
// tests each once, instead of again at every switch. Records from other hardware (another
// codec list or GPU) are deleted. Without a match the record returned is empty, with this
// stream filled in. @p why: a few words for the log, on what was found.
Record find(const QString& uuid, Kind kind, int width, int height, int fps, bool tenBit, bool yuv444,
            int hostCodecModes, const QString& hostGpu, QString* why = nullptr);
void save(const QString& uuid, Kind kind, const Record& record);
// Every record of the host goes; the next stream from it tests again.
void forgetHost(const QString& uuid);

// The rule. Too slow: the host needs more than a whole frame's time per frame, or more than
// 1% of the frames were dropped while the host needed over three quarters of it. Drops while
// the host has time to spare come from this side (a screen slower than the stream, say), and
// another codec would not change them.
bool tooSlow(double hostMs, double latePct, int fps);

// What Automatic does with one stream.
struct Plan {
    int codec = -1;        // the codec to stream in; -1: leave the list as it is
    int formatIndex = -1;  // its format to move to the front of the list
    int next = -1;         // the codec to switch to if this one is too slow
    bool test = false;     // watch this stream and decide
    bool conclude = false; // nothing left to try: this codec is the answer
};

// @p formats: this session's list in priority order, with the host's codecs, this PC's
// decoders and the HDR and 4:4:4 settings already applied (Session::validateLaunch()). Only
// formats with the same HDR and 4:4:4 as its first one are candidates, so the test never
// trades the picture asked for for speed. A codec found too slow is skipped; when every
// candidate was, the least slow one is used.
Plan plan(const QList<int>& formats, const Record& record);

// "HEVC at 2880×1800, 120 FPS (tested 29 Nov: AV1 9.1 ms per frame, too slow · HEVC 7.2 ms)",
// or the test so far.
QString describe(const Record& record);

// One line per record, each starting with the host's name; empty when it was never tested.
QString summaryForHost(const QString& uuid, const QString& hostName);

}
