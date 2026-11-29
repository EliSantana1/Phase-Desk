// The per-host codec test (app/backend/codectest.h): the rule, the plan for a stream, and the
// store. Settings go to a temporary folder.
#include "codectest.h"

#include <Limelight.h>

#include <QCoreApplication>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdio>

using namespace CodecTest;

static int failures = 0;

#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static Record failed(Record r, int codec, double ms)
{
    r.trials[codec].measured = true;
    r.trials[codec].keepsUp = false;
    r.trials[codec].hostMs = ms;
    return r;
}

static void testRule()
{
    // An ARM64 tablet host to a laptop, 2880x1800 at 120 FPS, client's figures (29/11/2026).
    CHECK(tooSlow(8.8, 8.81, 120));   // AV1: stuttered
    CHECK(!tooSlow(7.1, 0.10, 120));  // HEVC: smooth
    // More than a frame's time per frame, even with no drops.
    CHECK(tooSlow(8.5, 0.0, 120));
    // Drops while the host has time to spare come from this side: not the codec's fault.
    CHECK(!tooSlow(4.0, 30.0, 120));
    // Drops with the host near its limit.
    CHECK(tooSlow(7.0, 2.0, 120));
    CHECK(!tooSlow(7.0, 0.9, 120));
    // 60 FPS gives twice the time.
    CHECK(!tooSlow(8.8, 0.0, 60));
    CHECK(!tooSlow(0, 50.0, 120));    // no times from the host: nothing to judge
}

static void testPlan()
{
    const QList<int> sdr = { VIDEO_FORMAT_AV1_MAIN8, VIDEO_FORMAT_H265, VIDEO_FORMAT_H264 };
    Record r;

    Plan p = plan(sdr, r);
    CHECK(p.codec == AV1 && p.formatIndex == 0 && p.next == HEVC && p.test && !p.conclude);

    p = plan(sdr, failed(r, AV1, 8.8));
    CHECK(p.codec == HEVC && p.formatIndex == 1 && p.next == H264 && p.test);

    p = plan(sdr, failed(failed(r, AV1, 8.8), HEVC, 8.6));
    CHECK(p.codec == H264 && p.formatIndex == 2 && !p.test && p.conclude);

    // Every one too slow: the least slow.
    p = plan(sdr, failed(failed(failed(r, AV1, 9.0), HEVC, 8.6), H264, 8.7));
    CHECK(p.codec == HEVC && p.conclude && !p.test);

    Record chosen = r;
    chosen.choice = HEVC;
    p = plan(sdr, chosen);
    CHECK(p.codec == HEVC && p.formatIndex == 1 && !p.test && !p.conclude);

    // HDR: H.264 has no 10-bit, so it is never a candidate and HDR is kept.
    const QList<int> hdr = { VIDEO_FORMAT_AV1_MAIN10, VIDEO_FORMAT_H265_MAIN10,
                             VIDEO_FORMAT_AV1_MAIN8, VIDEO_FORMAT_H265, VIDEO_FORMAT_H264 };
    p = plan(hdr, r);
    CHECK(p.codec == AV1 && p.next == HEVC && p.test);
    p = plan(hdr, failed(r, AV1, 9.0));
    CHECK(p.codec == HEVC && p.formatIndex == 1 && !p.test && p.conclude);

    // One codec only: nothing to test.
    p = plan({ VIDEO_FORMAT_H264 }, r);
    CHECK(p.codec == H264 && !p.test && !p.conclude);

    // No AV1 on the host: HEVC first, H.264 next.
    p = plan({ VIDEO_FORMAT_H265, VIDEO_FORMAT_H264 }, r);
    CHECK(p.codec == HEVC && p.formatIndex == 0 && p.next == H264 && p.test);

    // AV1 decoded in software only went to the end of the list: HEVC first.
    p = plan({ VIDEO_FORMAT_H265, VIDEO_FORMAT_H264, VIDEO_FORMAT_AV1_MAIN8 }, r);
    CHECK(p.codec == HEVC && p.next == H264);

    // PyroWave only: not Automatic's to change.
    p = plan({ VIDEO_FORMAT_PYROWAVE }, r);
    CHECK(p.codec == -1);
}

static void testStore()
{
    const QString host = QStringLiteral("0123-host");
    const int modes = SCM_H264 | SCM_HEVC | SCM_AV1_MAIN8;

    Record r = find(host, Kind::Desktop, 2880, 1800, 120, false, false, modes, QString());
    CHECK(r.isEmpty() && r.width == 2880 && r.fps == 120);

    r = failed(r, AV1, 8.8);
    r.trials[AV1].latePct = 8.81;
    save(host, Kind::Desktop, r);

    QString why;
    Record back = find(host, Kind::Desktop, 2880, 1800, 120, false, false, modes, QString(), &why);
    CHECK(back.trials[AV1].measured && !back.trials[AV1].keepsUp);
    CHECK(qAbs(back.trials[AV1].hostMs - 8.8) < 0.001 && qAbs(back.trials[AV1].latePct - 8.81) < 0.001);
    CHECK(back.choice == -1);

    // Close enough: the same record.
    back = find(host, Kind::Desktop, 2880, 1800, 110, false, false, modes, QString());
    CHECK(back.trials[AV1].measured && back.fps == 120);
    // Another kind of stream: a test of its own.
    CHECK(find(host, Kind::Desktop, 1920, 1080, 60, false, false, modes, QString()).isEmpty());
    CHECK(find(host, Kind::Desktop, 2880, 1800, 120, true, false, modes, QString()).isEmpty());
    // The other kind of display: a test of its own.
    CHECK(find(host, Kind::Virtual, 2880, 1800, 120, false, false, modes, QString()).isEmpty());

    back.choice = HEVC;
    back.trials[HEVC].measured = true;
    back.trials[HEVC].keepsUp = true;
    back.trials[HEVC].hostMs = 7.1;
    back.decidedAt = QDateTime::currentDateTimeUtc();
    save(host, Kind::Desktop, back);
    back = find(host, Kind::Desktop, 2880, 1800, 120, false, false, modes, QString());
    CHECK(back.choice == HEVC);
    const QString text = describe(back);
    CHECK(text.startsWith(QStringLiteral("HEVC at 2880×1800, 120 FPS (tested ")));
    CHECK(text.contains(QStringLiteral("AV1 8.8 ms per frame, too slow")) && text.contains(QStringLiteral("HEVC 7.1 ms")));
    std::printf("describe: %s\n", qPrintable(text));
    std::printf("summary: %s\n", qPrintable(summaryForHost(host, QStringLiteral("Office-PC"))));

    // New hardware: the old results are gone.
    CHECK(find(host, Kind::Desktop, 2880, 1800, 120, false, false, modes | SCM_AV1_MAIN10, QString(), &why).isEmpty());
    std::printf("why: %s\n", qPrintable(why));
    CHECK(find(host, Kind::Desktop, 2880, 1800, 120, false, false, modes, QString()).isEmpty());

    // At most kMaxRecords per host and kind.
    for (int i = 0; i < kMaxRecords + 2; i++) {
        Record x = find(host, Kind::Desktop, 640 * (i + 1), 480, 60, false, false, modes, QString());
        x.choice = H264;
        save(host, Kind::Desktop, x);
    }
    QSettings s;
    s.beginGroup(QStringLiteral("codectest/") + host + QStringLiteral("/desktop"));
    CHECK(s.childGroups().size() == kMaxRecords);
    s.endGroup();

    forgetHost(host);
    CHECK(summaryForHost(host, QStringLiteral("Office-PC")).isEmpty());
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("codectest"));
    QCoreApplication::setApplicationName(QStringLiteral("codectest"));

    testRule();
    testPlan();
    testStore();

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
