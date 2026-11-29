#include "sessionlink.h"

#include "streaming/session.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN32
#include <windows.h>
#endif

SessionLink* SessionLink::s_Current = nullptr;

SessionLink* SessionLink::createFromEnvironment(const QString& hostUuid, QObject* parent)
{
    const QString server = qEnvironmentVariable("PD_SESSION_IPC");
    if (server.isEmpty())
        return nullptr;
    bool ok = false;
    int vd = qEnvironmentVariableIntValue("PD_SESSION_VD", &ok);
    if (!ok || vd < -1 || vd > 1) vd = -1;
    // The main window's key for this window: the host's uuid, or "<uuid>#monitor".
    const QString key = qEnvironmentVariable("PD_SESSION_KEY");
    return new SessionLink(server, key.isEmpty() ? hostUuid : key, vd, parent);
}

SessionLink::SessionLink(const QString& server, const QString& uuid, int vdMode, QObject* parent)
    : QObject(parent), m_Server(server), m_Uuid(uuid), m_VdMode(vdMode)
{
    s_Current = this;
    // A Remote Monitor window knows it is one; the main window's state confirms the rest.
    m_MonitorOpen = isMonitorWindow();
    m_MainOpen = !isMonitorWindow();
    // Before the thread starts, so it runs before anything else on the way out: the main
    // window learns this was an orderly end, not a crash, while the link is still up.
    connect(qApp, &QCoreApplication::aboutToQuit, this, &SessionLink::sayGoodbye, Qt::DirectConnection);
    m_Thread = QThread::create([this]() { run(); });
    m_Thread->setObjectName(QStringLiteral("SessionLink"));
    m_Thread->start();
}

void SessionLink::setSession(Session* session)
{
    m_Session = session;
    // Never a session that is gone: the link thread reads this pointer.
    if (session)
        connect(session, &QObject::destroyed, this, [this, session]() {
            Session* expected = session;
            m_Session.compare_exchange_strong(expected, nullptr);
        }, Qt::DirectConnection);
}

void SessionLink::run()
{
    // Connected for as long as this process lives; reconnected if the main window is closed
    // and opened again, so the new one learns about this session too.
    QLocalSocket socket;
    QByteArray buffer;
    QObject::connect(&socket, &QLocalSocket::readyRead, [&]() {
        buffer += socket.readAll();
        int nl;
        while ((nl = buffer.indexOf('\n')) >= 0) {
            handle(buffer.left(nl).trimmed());
            buffer.remove(0, nl + 1);
        }
    });
    QObject::connect(&socket, &QLocalSocket::connected, [&]() {
        QJsonObject hello { { QStringLiteral("t"), QStringLiteral("hello") }, { QStringLiteral("uuid"), m_Uuid },
                            { QStringLiteral("pid"), QCoreApplication::applicationPid() }, { QStringLiteral("vd"), m_VdMode } };
        socket.write(QJsonDocument(hello).toJson(QJsonDocument::Compact) + '\n');
        socket.flush();
    });
    QTimer retry;
    retry.setInterval(2000);
    QSize sentSize;
    QObject::connect(&retry, &QTimer::timeout, [&]() {
        if (socket.state() == QLocalSocket::UnconnectedState) { socket.connectToServer(m_Server); sentSize = QSize(); return; }
        // The stream's size, for the card ("Desktop · 2560 × 1440"), once it is known.
        if (sentSize.isValid()) return;     // sent once: the size does not change
        Session* session = m_Session.load();
        const QSize size = session ? session->streamSize() : QSize();
        if (socket.state() == QLocalSocket::ConnectedState && size.width() > 0 && size != sentSize) {
            QJsonObject o { { QStringLiteral("t"), QStringLiteral("size") }, { QStringLiteral("w"), size.width() }, { QStringLiteral("h"), size.height() } };
            socket.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
            socket.flush();
            sentSize = size;
        }
    });
    retry.start();
    socket.connectToServer(m_Server);
    QThread::currentThread()->setPriority(QThread::LowPriority);
    QObject worker;
    m_Socket = &socket;
    m_Worker = &worker;
    // This thread's own event loop: it keeps running while the session's SDL loop holds the
    // main thread. Ended by sayGoodbye().
    QEventLoop loop;
    loop.exec();
    m_Worker = nullptr;
    m_Socket = nullptr;
}

bool SessionLink::send(const QByteArray& line)
{
    QObject* worker = m_Worker.load();
    if (worker == nullptr || QThread::currentThread() == m_Thread) {
        return false;
    }
    bool written = false;
    // Written by the link thread, which owns the socket; this thread waits for it (a few ms).
    QMetaObject::invokeMethod(worker, [this, &line, &written]() {
        if (m_Socket == nullptr || m_Socket->state() != QLocalSocket::ConnectedState) return;
        m_Socket->write(line + '\n');
        m_Socket->flush();
        m_Socket->waitForBytesWritten(500);
        written = true;
    }, Qt::BlockingQueuedConnection);
    return written;
}

bool SessionLink::request(const QString& what, const QString& token)
{
#ifdef Q_OS_WIN32
    // Windows lets a window take the foreground only when the process the user is working in
    // allows it, and the main window (which passes requests on) is in the background. This
    // window has the user's click: it lets the window that is shown or opened come forward.
    AllowSetForegroundWindow(ASFW_ANY);
#endif
    QJsonObject o { { QStringLiteral("t"), QStringLiteral("request") }, { QStringLiteral("what"), what } };
    if (!token.isEmpty()) o.insert(QStringLiteral("token"), token);
    return send(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

bool SessionLink::report(const QString& type, const QString& text, bool confirm)
{
    QJsonObject o { { QStringLiteral("t"), type } };
    if (!text.isEmpty()) o.insert(QStringLiteral("text"), text);
    if (confirm) o.insert(QStringLiteral("confirm"), true);
    return send(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

bool SessionLink::progress(const QString& stage, const QString& name)
{
    QJsonObject o { { QStringLiteral("t"), QStringLiteral("stage") }, { QStringLiteral("s"), stage } };
    if (!name.isEmpty()) o.insert(QStringLiteral("name"), name);
    return send(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void SessionLink::sayGoodbye()
{
    send(QByteArrayLiteral(R"({"t":"bye"})"));
    // Then the link thread stops, and is waited for: it must not outlive what it reads.
    if (m_Thread != nullptr) {
        m_Thread->exit();
        m_Thread->wait(2000);
    }
}

void SessionLink::handle(const QByteArray& line)
{
    const QJsonObject o = QJsonDocument::fromJson(line).object();
    const QString t = o.value(QStringLiteral("t")).toString();
    // The session streaming now (after a reconnect it is a new one), else the one being set up.
    Session* session = Session::get() != nullptr ? Session::get() : m_Session.load();
    if (t == QLatin1String("end") || t == QLatin1String("abort")) {
        // "abort": the main window gave up waiting. The window closes; a session the host had
        // already started for it is ended there by the main window (SessionWindows::leftOnHost).
        if (session) session->requestEnd(t == QLatin1String("end"));
        else QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);
    }
    else if (t == QLatin1String("state")) {
        m_MonitorOpen = o.value(QStringLiteral("monitor")).toBool();
        m_MainOpen = o.value(QStringLiteral("main")).toBool();
    }
    else if (t == QLatin1String("raise")) {
        const QString token = o.value(QStringLiteral("token")).toString();
        if (session) Session::requestRaise(token);
        emit raiseRequested(token);
    }
}
