#pragma once

#include "../backend/codectest.h"

#include <QString>
#include <cstdint>

class Session;
struct CodecTestWindow;

/**
 * Watches one stream under Automatic and decides whether its codec keeps up on this host
 * (backend/codectest.h has the why and the rule).
 *
 * Driven by the session's SDL loop, which calls tick() on every pass: Qt is paused while a
 * stream runs, so a QTimer here would only fire on the platforms whose window-message pump
 * happens to deliver Qt's timers too. It reads the decoder's statistics once a second, when
 * a new one-second window has closed, and keeps only the windows in which the picture was
 * busy — a still desktop costs the host less per frame than one in use, and would pass a
 * codec that stutters as soon as something moves.
 */
class CodecTester
{
public:
    CodecTester(Session* session, const QString& uuid, const QString& hostName,
                CodecTest::Kind kind, const CodecTest::Record& record, const CodecTest::Plan& plan,
                int fps, int bitrateKbps);
    // Logs how far a test got when the stream ends before it decided.
    ~CodecTester();

    void tick();

private:
    bool readWindow(CodecTestWindow& w);
    void decide();
    void conclude();
    void finish(int codec);
    void notice(const QString& text);
    void showPendingNotice();
    // "AV1 was too slow on Office-PC." for the codecs already found too slow, or empty.
    // @p hostNamed: the sentence before named the host, so this one says "it".
    QString failedList(bool hostNamed) const;

    // Windows left out at the start: the first picture and the encoder settling.
    static constexpr int kSkipWindows = 3;
    // Busy seconds measured before deciding.
    static constexpr int kBusyWindows = 6;
    // A host whose busy windows carry no per-frame times by then is not tested.
    static constexpr int kBusyWindowsWithoutTimes = 10;

    Session* m_Session;
    QString m_Uuid;
    QString m_Host;
    CodecTest::Kind m_Kind;
    CodecTest::Record m_Record;
    CodecTest::Plan m_Plan;
    int m_Fps;
    double m_Mbps;

    uint64_t m_NextLookAt = 0;
    uint64_t m_LastWindowUs = UINT64_MAX;
    int m_Windows = 0;
    int m_BusyWithoutTimes = 0;
    int m_BusyWindows = 0;
    uint64_t m_LatencyTotal = 0;   // tenths of a millisecond
    uint64_t m_LatencyFrames = 0;
    uint64_t m_Decoded = 0;
    uint64_t m_Late = 0;
    bool m_Announced = false;
    bool m_Done = false;

    QString m_PendingNotice;
    uint64_t m_NoticeGiveUpAt = 0;
    uint64_t m_ReconnectAt = 0;
};
