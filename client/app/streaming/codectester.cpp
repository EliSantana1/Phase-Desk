#include "codectester.h"

#include "session.h"
#include "video/ffmpeg.h"

#include <QObject>
#include <QStringList>

#include <algorithm>

CodecTester::CodecTester(Session* session, const QString& uuid, const QString& hostName,
                         CodecTest::Kind kind, const CodecTest::Record& record,
                         const CodecTest::Plan& plan, int fps, int bitrateKbps)
    : m_Session(session),
      m_Uuid(uuid),
      m_Host(hostName),
      m_Kind(kind),
      m_Record(record),
      m_Plan(plan),
      m_Fps(fps),
      m_Mbps(bitrateKbps / 1000.0)
{
}

CodecTester::~CodecTester()
{
    if (!m_Done && !m_Plan.conclude) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Codec test for %s: not decided, %d busy seconds of the %d needed in %d windows (%d busy without host times); the next stream goes on with it",
                    qPrintable(m_Host), m_BusyWindows, kBusyWindows, m_Windows, m_BusyWithoutTimes);
    }
}

bool CodecTester::readWindow(CodecTestWindow& w)
{
    // The decoder is not a usable object while it is being replaced (see the sampler).
    if (m_Session->isReplacingVideoDecoder()) {
        return false;
    }
    SDL_LockMutex(m_Session->decoderLock());
    auto* ffDec = dynamic_cast<FFmpegVideoDecoder*>(m_Session->videoDecoder());
    if (ffDec) {
        w = ffDec->getCodecTestWindow();
    }
    SDL_UnlockMutex(m_Session->decoderLock());

    if (!w.valid || w.startUs == m_LastWindowUs) {
        return false;
    }
    m_LastWindowUs = w.startUs;
    return true;
}

void CodecTester::tick()
{
    const uint64_t now = SDL_GetTicks64();
    showPendingNotice();

    if (m_ReconnectAt != 0 && now >= m_ReconnectAt) {
        m_ReconnectAt = 0;
        // The same reconnect as a change in the session menu, with the values the stream
        // runs at now; only the codec differs, because the record now says this one is too
        // slow and the new session's Automatic skips it.
        StreamingPreferences* sp = m_Session->m_Preferences;
        int w, h, fps, kbps;
        sp->resolveForScreen(w, h, fps, kbps);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Codec test: reconnecting to %s in %s",
                    qPrintable(m_Host), qPrintable(CodecTest::codecName(m_Plan.next)));
        m_Session->requestReconfigure(w, h, fps, kbps, sp->enableHdr, int(sp->framePacingMode));
        return;
    }

    if (m_Done || now < m_NextLookAt) {
        return;
    }
    m_NextLookAt = now + 250;

    CodecTestWindow w;
    if (!readWindow(w)) {
        return;
    }
    if (++m_Windows <= kSkipWindows) {
        return;
    }

    if (m_Plan.conclude) {
        conclude();
        return;
    }

    if (!m_Announced) {
        m_Announced = true;
        const QString failed = failedList(false);
        notice(failed.isEmpty()
               ? QObject::tr("Testing codecs for %1: %2 first. Use it as usual.")
                     .arg(m_Host, CodecTest::codecName(m_Plan.codec))
               : QObject::tr("%1 Testing %2 now.").arg(failed, CodecTest::codecName(m_Plan.codec)));
    }

    // Busy: close to the stream's frame rate, and enough video that the picture is changing
    // rather than repeating itself.
    const bool busy = w.fps >= 0.5 * m_Fps && w.mbps >= std::max(2.0, 0.03 * m_Mbps);
    if (!busy) {
        return;
    }
    // Only busy windows say whether the host sends its times: a host sends them only with
    // frames it captured, and a still screen is mostly repeats. A two-GPU laptop host, 29/11/2026:
    // one timed frame in 30 s of a still desktop at 15 FPS.
    if (w.hostLatencyFrames == 0) {
        if (++m_BusyWithoutTimes >= kBusyWindowsWithoutTimes && m_BusyWindows == 0) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Codec test: %s sends no time per frame, so its codecs can't be tested; Automatic keeps its usual order",
                        qPrintable(m_Host));
            m_Done = true;
        }
        return;
    }
    m_BusyWindows++;
    m_LatencyTotal += w.hostLatencyTotal;
    m_LatencyFrames += w.hostLatencyFrames;
    m_Decoded += w.decoded;
    m_Late += w.pacerDropped;
    if (m_BusyWindows >= kBusyWindows) {
        decide();
    }
}

void CodecTester::decide()
{
    const int codec = m_Plan.codec;
    const double hostMs = double(m_LatencyTotal) / 10.0 / double(m_LatencyFrames);
    const double latePct = m_Decoded > 0 ? 100.0 * double(m_Late) / double(m_Decoded) : 0.0;
    const bool slow = CodecTest::tooSlow(hostMs, latePct, m_Fps);

    CodecTest::Trial& t = m_Record.trials[codec];
    t.measured = true;
    t.keepsUp = !slow;
    t.hostMs = hostMs;
    t.latePct = latePct;

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Codec test for %s: %s took %.2f ms per frame on the host (a frame lasts %.2f ms), %.2f%% of frames dropped, over %d busy seconds: %s",
                qPrintable(m_Host), qPrintable(CodecTest::codecName(codec)), hostMs, 1000.0 / m_Fps,
                latePct, m_BusyWindows, slow ? "too slow" : "keeps up");

    if (!slow) {
        finish(codec);
        return;
    }

    CodecTest::save(m_Uuid, m_Kind, m_Record);
    notice(QObject::tr("%1 is too slow on %2. Switching to %3…")
               .arg(CodecTest::codecName(codec), m_Host, CodecTest::codecName(m_Plan.next)));
    m_Done = true;
    // Long enough to read the notice; the stream goes on meanwhile.
    m_ReconnectAt = SDL_GetTicks64() + 2500;
}

void CodecTester::conclude()
{
    const int codec = m_Plan.codec;
    const CodecTest::Trial& t = m_Record.trials[codec];
    if (t.measured && !t.keepsUp) {
        // Every codec this stream can use was too slow; this one was the least slow.
        m_Record.choice = codec;
        m_Record.decidedAt = QDateTime::currentDateTimeUtc();
        CodecTest::save(m_Uuid, m_Kind, m_Record);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Codec test for %s: every codec was too slow for this stream; %s, the fastest, from now on",
                    qPrintable(m_Host), qPrintable(CodecTest::codecName(codec)));
        notice(QObject::tr("%1 is the fastest codec on %2, but it can't keep up with this stream. A lower resolution or frame rate would help.")
                   .arg(CodecTest::codecName(codec), m_Host));
        m_Done = true;
        return;
    }
    finish(codec);
}

void CodecTester::finish(int codec)
{
    m_Record.choice = codec;
    m_Record.decidedAt = QDateTime::currentDateTimeUtc();
    CodecTest::save(m_Uuid, m_Kind, m_Record);
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Codec test for %s: %s from now on",
                qPrintable(m_Host), qPrintable(CodecTest::codecName(codec)));

    const QString failed = failedList(true);
    notice(failed.isEmpty()
           ? QObject::tr("Using %1 for %2 from now on. It keeps up.").arg(CodecTest::codecName(codec), m_Host)
           : QObject::tr("Using %1 for %2 from now on. %3").arg(CodecTest::codecName(codec), m_Host, failed));
    m_Done = true;
}

QString CodecTester::failedList(bool hostNamed) const
{
    QStringList names;
    for (int c = 0; c < CodecTest::CodecCount; c++) {
        const CodecTest::Trial& t = m_Record.trials[c];
        if (c != m_Plan.codec && t.measured && !t.keepsUp) {
            names.append(CodecTest::codecName(c));
        }
    }
    if (names.isEmpty()) return QString();
    const QString on = hostNamed ? QObject::tr("it") : m_Host;
    if (names.size() == 1) return QObject::tr("%1 was too slow on %2.").arg(names[0], on);
    return QObject::tr("%1 and %2 were too slow on %3.").arg(names[0], names[1], on);
}

void CodecTester::notice(const QString& text)
{
    m_PendingNotice = text;
    m_NoticeGiveUpAt = SDL_GetTicks64() + 15000;
    showPendingNotice();
}

void CodecTester::showPendingNotice()
{
    if (m_PendingNotice.isEmpty()) {
        return;
    }
    if (SDL_GetTicks64() > m_NoticeGiveUpAt) {
        m_PendingNotice.clear();
        return;
    }
    // The status corner is shared: wait while controller mouse mode or a connection warning
    // holds it, rather than lose the message.
    if (m_Session->m_MouseEmulationRefCount > 0 ||
        m_Session->m_OverlayManager.isOverlayEnabled(Overlay::OverlayStatusUpdate)) {
        return;
    }
    m_Session->showTimedNotice(m_PendingNotice);
    // Longer than a clipboard notice: these are a sentence or two.
    m_Session->m_HostClipNoticeUntil = SDL_GetTicks64() + 6000;
    m_PendingNotice.clear();
}
