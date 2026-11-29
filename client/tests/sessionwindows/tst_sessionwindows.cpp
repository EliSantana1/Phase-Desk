// The main window's watch over the session windows it starts (SessionWindows), end to end:
// this binary is the main window, and starts itself ("stream" argument) as each session window,
// which then says what a real one would (hello, stage, connected, shown, failed, bye) on the
// real socket, following the script in PD_TEST_SCRIPT.
//
// Run with XDG_RUNTIME_DIR pointing at an empty private directory, so the test's socket never
// replaces a running Phase Desk's.

#include "sessionwindows.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <cstdio>

// ── Fake session window ─────────────────────────────────────────────────────────────────

static int runFakeWindow()
{
    const QString key = qEnvironmentVariable("PD_SESSION_KEY");
    const QStringList steps = qEnvironmentVariable("PD_TEST_SCRIPT").split(QLatin1Char(';'), Qt::SkipEmptyParts);
    QLocalSocket socket;
    socket.connectToServer(qEnvironmentVariable("PD_SESSION_IPC"));
    if (!socket.waitForConnected(5000)) return 3;
    const auto write = [&](const QJsonObject& o) {
        socket.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
        socket.flush();
        socket.waitForBytesWritten(1000);
    };
    // The main window's "abort": a real window closes.
    bool aborted = false;
    QObject::connect(&socket, &QLocalSocket::readyRead, [&]() {
        while (socket.canReadLine()) {
            if (socket.readLine().contains("\"abort\"")) aborted = true;
        }
    });
    for (const QString& step : steps) {
        const QStringList p = step.split(QLatin1Char(':'));
        const QString what = p.value(0);
        if (what == QLatin1String("hello")) {
            write({ { "t", "hello" }, { "uuid", key }, { "pid", QCoreApplication::applicationPid() }, { "vd", -1 } });
        } else if (what == QLatin1String("stage")) {
            QJsonObject o { { "t", "stage" }, { "s", p.value(1) } };
            if (!p.value(2).isEmpty()) o.insert("name", p.value(2));
            write(o);
        } else if (what == QLatin1String("failed")) {
            QJsonObject o { { "t", "failed" }, { "text", "test failure" } };
            if (p.value(1) == QLatin1String("confirm")) o.insert("confirm", true);
            write(o);
        } else if (what == QLatin1String("wait") || what == QLatin1String("hang")) {
            QElapsedTimer t;
            t.start();
            const qint64 ms = what == QLatin1String("hang") ? 120000 : p.value(1).toLongLong();
            while (t.elapsed() < ms && !aborted) {
                socket.waitForReadyRead(100);
                QCoreApplication::processEvents();
            }
            if (aborted) return 0;
        } else if (what == QLatin1String("quit")) {
            return 0;
        } else {
            write({ { "t", what } });    // connected, shown, bye
        }
    }
    return 0;
}

// ── The main window ─────────────────────────────────────────────────────────────────────

struct Case {
    const char* name;
    bool monitor;
    const char* script;
    // Expected once the window is gone.
    const char* problem;
    int leftOnHost;
    int monitorFailed;
    const char* stage;      // problemStage() for a timeout, else nullptr
};

static int g_Failures = 0;

static void check(bool ok, const QString& what)
{
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
    if (!ok) g_Failures++;
}

int main(int argc, char** argv)
{
    if (argc > 1 && QByteArray(argv[1]) == "stream") {
        QCoreApplication app(argc, argv);
        return runFakeWindow();
    }

    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    SessionWindows::allowServer();
    SessionWindows* sw = SessionWindows::get();

    int left = 0, monitorFailed = 0;
    QObject::connect(sw, &SessionWindows::leftOnHost, [&](const QString&) { left++; });
    QObject::connect(sw, &SessionWindows::monitorFailed, [&](const QString&, const QString&) { monitorFailed++; });

    const Case cases[] = {
        // 28/11/2026: the computer took 7 s to make its virtual display, and the stream came up
        // 11 s after the click. The old 10 s limit from the click gave up on a working stream.
        { "slow computer, stream comes up after 11 s", false,
          "hello;stage:launch;wait:8000;stage:answered;stage:connect:RTSP handshake;wait:2500;connected;shown;wait:1500;bye;quit",
          "", 0, 0, nullptr },
        { "fails after the computer started the session", false,
          "hello;stage:launch;stage:answered;stage:connect:audio stream;failed;quit",
          "error", 1, 0, nullptr },
        { "cancelled after the computer started the session", false,
          "hello;stage:launch;stage:answered;bye;quit",
          "", 1, 0, nullptr },
        { "computer asks to close another session (nothing was started)", false,
          "hello;stage:launch;failed:confirm;quit",
          "confirm", 0, 0, nullptr },
        { "crashes before the computer answered", false,
          "hello;stage:launch;quit",
          "crashed", 0, 0, nullptr },
        { "host control fails (runs beside another session)", false,
          "hello;stage:launch;stage:control;failed;quit",
          "error", 0, 0, nullptr },
        { "ends normally after its picture was shown", false,
          "hello;stage:launch;stage:answered;connected;shown;bye;quit",
          "", 0, 0, nullptr },
        { "Remote Monitor window fails", true,
          "hello;stage:launch;stage:answered;failed;quit",
          "", 0, 1, nullptr },
        { "stops answering in a connection step", false,
          "hello;stage:launch;stage:answered;stage:connect:audio stream;hang",
          "timeout", 1, 0, "starting the stream (audio stream)" },
    };

    int n = 0;
    for (const Case& c : cases) {
        const QString uuid = QStringLiteral("TEST-%1").arg(++n);
        const QString key = c.monitor ? sw->monitorKey(uuid) : uuid;
        std::printf("%s\n", c.name);
        left = 0;
        monitorFailed = 0;
        qputenv("PD_TEST_SCRIPT", c.script);
        const bool started = c.monitor ? sw->launchMonitor(uuid, QStringLiteral("Remote Monitor"))
                                       : sw->launch(uuid, QStringLiteral("Desktop"), -1);
        check(started, "window started");
        // Until the window is gone (and anything it set off has happened), 60 s at most.
        QElapsedTimer t;
        t.start();
        while (sw->isOpen(key) && t.elapsed() < 60000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
            QThread::msleep(20);
        }
        for (int i = 0; i < 20; i++) { QCoreApplication::processEvents(); QThread::msleep(10); }
        check(!sw->isOpen(key), QStringLiteral("window gone after %1 ms").arg(t.elapsed()));
        if (!c.monitor) {
            check(sw->problem(uuid) == QLatin1String(c.problem),
                  QStringLiteral("card problem \"%1\" (expected \"%2\")").arg(sw->problem(uuid), c.problem));
        }
        check(left == c.leftOnHost, QStringLiteral("session ended on the host %1 time(s) (expected %2)").arg(left).arg(c.leftOnHost));
        check(monitorFailed == c.monitorFailed, QStringLiteral("Remote Monitor message %1 (expected %2)").arg(monitorFailed).arg(c.monitorFailed));
        if (c.stage) {
            check(sw->problemStage(uuid) == QLatin1String(c.stage),
                  QStringLiteral("stuck step \"%1\"").arg(sw->problemStage(uuid)));
        }
    }
    std::printf("%s: %d failure(s)\n", g_Failures ? "FAILED" : "PASSED", g_Failures);
    return g_Failures ? 1 : 0;
}
