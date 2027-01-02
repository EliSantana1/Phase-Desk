#include "sessionwindows.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>

#ifdef Q_OS_WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#endif
#ifdef PD_KWINDOWSYSTEM
#include <KWaylandExtras>
#endif

// A starting session window says how far it has got (SessionLink::progress), and each limit
// below counts from the last thing it said. They are backstops only: every one of these steps
// has a limit of its own inside the window, which then reports the real reason itself. The main
// window steps in only for a window that has stopped answering, so each limit is the window's
// own for that step plus a margin.
//   Starting: finding the computer (waking it if it sleeps) and its apps, 30 + 10 s in the window
//   (cli/startstream.cpp COMPUTER_SEEK_TIMEOUT, APP_SEEK_TIMEOUT).
static const int k_StartLimitMs = 50000;
//   Preparing the connection: matching the host's link speed, 40 s at most (LinkMatcher).
static const int k_LinkLimitMs = 50000;
//   The computer starting the session (making a virtual display can take a while): the window's
//   request waits up to 120 s (backend/nvhttp.cpp LAUNCH_TIMEOUT_MS).
static const int k_LaunchLimitMs = 130000;
//   Each connection step once the computer has answered; each has a timeout of its own of
//   10 to 15 s in the connection library.
static const int k_ConnectStepLimitMs = 30000;

static int stageLimitMs(const QString& stage)
{
    if (stage.isEmpty()) return k_StartLimitMs;
    if (stage == QLatin1String("link")) return k_LinkLimitMs;
    if (stage == QLatin1String("launch")) return k_LaunchLimitMs;
    return k_ConnectStepLimitMs;    // "answered", "control" and "connect"
}
// After "abort", the window has this long to close on its own before it is ended.
static const int k_AbortGraceMs = 1500;

bool SessionWindows::s_ServerAllowed = false;

// The process is still running. Used only for windows that have not reported in yet, so a
// window that fails at start is noticed at once rather than after the timeout.
static bool processAlive(qint64 pid)
{
    if (pid <= 0) return true;      // unknown: leave it to the timeout
#ifdef Q_OS_WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
#else
    // startDetached() double-forks, so the window is not our child: no zombie to reap.
    return ::kill(pid_t(pid), 0) == 0 || errno != ESRCH;
#endif
}

static void killProcess(qint64 pid)
{
    if (pid <= 0) return;
#ifdef Q_OS_WIN32
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(pid));
    if (h) { TerminateProcess(h, 1); CloseHandle(h); }
#else
    ::kill(pid_t(pid), SIGKILL);
#endif
}

SessionWindows* SessionWindows::get(QQmlEngine*)
{
    static SessionWindows* instance = new SessionWindows();
    return instance;
}

QString SessionWindows::serverName()
{
#ifdef Q_OS_WIN32
    return QStringLiteral("PhaseDesk-Sessions");
#else
    // Inside the Flatpak, $XDG_RUNTIME_DIR/app/<id> is shared by every instance of the app, so
    // a session window started before the main window was reopened finds the new one.
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    const QString appDir = runtime + QStringLiteral("/app/") + qEnvironmentVariable("FLATPAK_ID");
    const QString dir = (!qEnvironmentVariableIsEmpty("FLATPAK_ID") && QDir(appDir).exists()) ? appDir : runtime;
    return dir + QStringLiteral("/phasedesk-sessions");
#endif
}

SessionWindows::SessionWindows(QObject* parent) : QObject(parent)
{
    if (!s_ServerAllowed)
        return;
    m_Server = new QLocalServer(this);
    m_Server->setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(serverName());
    if (!m_Server->listen(serverName()))
        qWarning() << "Session windows: cannot listen:" << m_Server->errorString();
    connect(m_Server, &QLocalServer::newConnection, this, &SessionWindows::onNewConnection);

    // Windows still starting: checked every second, and only while there are any.
    m_StartWatch = new QTimer(this);
    m_StartWatch->setInterval(1000);
    connect(m_StartWatch, &QTimer::timeout, this, &SessionWindows::checkStarting);
}

void SessionWindows::checkStarting()
{
    // Every window not yet streaming: one that died, or that has said nothing new for longer
    // than its current step allows, is taken off and its card says so.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QStringList died, late;
    bool waiting = false;
    for (auto it = m_Entries.constBegin(); it != m_Entries.constEnd(); ++it) {
        if (it->connected || it->ending) continue;
        if (!it->socket && !processAlive(it->pid)) died << it.key();
        else if (it->launchedMs && now - it->launchedMs > stageLimitMs(it->stage)) late << it.key();
        else waiting = true;
    }
    for (const QString& uuid : std::as_const(died)) {
        qInfo() << "Session windows: window for" << uuid << "closed before connecting";
        const Entry e = m_Entries.take(uuid);
        setProblem(uuid, QStringLiteral("crashed"));
        m_Problems[uuid].appName = e.appName;
        m_Problems[uuid].vdMode = e.vdMode;
        endMonitorOf(uuid);
        if (!e.monitor && e.hostAnswered && !e.shown) emit leftOnHost(uuid);
    }
    for (const QString& uuid : std::as_const(late)) {
        const Entry e = m_Entries.value(uuid);
        qInfo() << "Session windows: window for" << uuid << "said nothing for"
                << stageLimitMs(e.stage) << "ms at stage" << (e.stage.isEmpty() ? QStringLiteral("start") : e.stage)
                << e.stageName << "- giving up on it";
        abortWindow(uuid);
        if (e.monitor) {
            setProblem(uuid, QStringLiteral("timeout"),
                       tr("The Remote Monitor window stopped responding while %1.").arg(stageLabel(e.stage, e.stageName)));
        }
        else {
            setProblem(uuid, QStringLiteral("timeout"));
            m_Problems[uuid].appName = e.appName;
            m_Problems[uuid].vdMode = e.vdMode;
            m_Problems[uuid].stage = e.stage;
            m_Problems[uuid].stageName = e.stageName;
            // The host may have started the session (and its virtual display) for it.
            if (e.hostAnswered && !e.shown) {
                qInfo() << "Session windows: window for" << uuid << "left its session on the host"
                        << "(no picture was ever shown) - ending it there";
                emit leftOnHost(uuid);
            }
        }
    }
    if (!waiting) m_StartWatch->stop();
    if (!died.isEmpty() || !late.isEmpty()) bump();
}

void SessionWindows::endMonitorOf(const QString& uuid)
{
    if (isMonitorKey(uuid)) return;
    const QString key = monitorKey(uuid);
    auto it = m_Entries.find(key);
    if (it == m_Entries.end() || it->ending) return;
    qInfo() << "Session windows: the desktop window of" << uuid << "ended; ending its Remote Monitor";
    if (it->socket) {
        // Closing the window ends its stream; the host removes the display.
        it->ending = true;
        send(key, R"({"t":"end"})");
    }
    else {
        abortWindow(key);
    }
    bump();
}

void SessionWindows::abortWindow(const QString& uuid)
{
    // Off the list first, so its going away is not read as a crash; then asked to close, and
    // ended if it has not within a moment (a connection stuck in a call does not listen).
    auto it = m_Entries.find(uuid);
    if (it == m_Entries.end()) return;
    const qint64 pid = it->pid;
    if (it->socket) {
        it->socket->write(QByteArrayLiteral(R"({"t":"abort"})") + '\n');
        it->socket->flush();
    }
    m_Entries.erase(it);
    QTimer::singleShot(k_AbortGraceMs, this, [pid]() { if (processAlive(pid)) killProcess(pid); });
    endMonitorOf(uuid);
}

void SessionWindows::setProblem(const QString& uuid, const QString& kind, const QString& text)
{
    if (isMonitorKey(uuid)) {
        QString why = text;
        if (why.isEmpty()) {
            why = kind == QLatin1String("timeout") ? tr("The Remote Monitor window stopped responding.")
                                                   : tr("The Remote Monitor window closed unexpectedly.");
        }
        // Raised once the caller has finished with its entry.
        const QString host = uuid.chopped(8);
        QTimer::singleShot(0, this, [this, host, why]() { emit monitorFailed(host, why); });
        m_Problems.remove(uuid);
        return;
    }
    Problem& p = m_Problems[uuid];
    p.kind = kind;
    p.text = text;
    p.stage.clear();
    p.stageName.clear();
}

QString SessionWindows::problem(const QString& uuid) const { return m_Problems.value(uuid).kind; }

QString SessionWindows::problemText(const QString& uuid) const { return m_Problems.value(uuid).text; }

QString SessionWindows::problemStage(const QString& uuid) const
{
    const Problem p = m_Problems.value(uuid);
    return stageLabel(p.stage, p.stageName);
}

QString SessionWindows::stageLabel(const QString& stage, const QString& stageName)
{
    if (stage.isEmpty()) return tr("starting the session window");
    if (stage == QLatin1String("link")) return tr("preparing the connection");
    if (stage == QLatin1String("launch")) return tr("waiting for the computer to start the session");
    if (stage == QLatin1String("connect") && !stageName.isEmpty()) return tr("starting the stream (%1)").arg(stageName);
    return tr("starting the stream");
}

void SessionWindows::dismiss(const QString& uuid)
{
    if (m_Problems.remove(uuid)) bump();
}

bool SessionWindows::retry(const QString& uuid, bool replace, bool resume)
{
    const Problem p = m_Problems.value(uuid);
    if (p.kind.isEmpty()) return false;
    return launch(uuid, p.appName.isEmpty() ? QStringLiteral("Desktop") : p.appName, p.vdMode, resume && !replace, replace);
}

bool SessionWindows::launchMonitor(const QString& uuid, const QString& appName)
{
    if (uuid.isEmpty() || appName.trimmed().isEmpty()) return false;
    return launch(monitorKey(uuid), appName, -1);
}

bool SessionWindows::launch(const QString& key, const QString& appName, int vdMode, bool resume, bool replace)
{
    if (!m_Server || key.isEmpty() || m_Entries.contains(key))
        return false;

    // The key is the host's uuid, or for a Remote Monitor window "<uuid>#monitor".
    const bool monitor = isMonitorKey(key);
    const QString uuid = monitor ? key.chopped(8) : key;
    QProcess process;
    process.setProgram(QCoreApplication::applicationFilePath());
    process.setArguments({ QStringLiteral("stream"), uuid, appName.trimmed() });
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PD_SESSION_IPC"), serverName());
    env.insert(QStringLiteral("PD_SESSION_KEY"), key);
    env.insert(QStringLiteral("PD_SESSION_VD"), QString::number(vdMode));
    if (resume) env.insert(QStringLiteral("PD_SESSION_RESUME"), QStringLiteral("1"));
    if (replace) env.insert(QStringLiteral("PD_SESSION_REPLACE"), QStringLiteral("1"));
    // The new window is started by this click: it may take the focus.
    env.remove(QStringLiteral("XDG_ACTIVATION_TOKEN"));
    process.setProcessEnvironment(env);
    process.setStandardInputFile(QProcess::nullDevice());
    qint64 pid = 0;
    if (!process.startDetached(&pid)) {
        qWarning() << "Session windows: could not start a session window";
        return false;
    }
    m_Problems.remove(key);
    Entry e;
    e.pid = pid;
    e.startedMs = e.launchedMs = QDateTime::currentMSecsSinceEpoch();
    e.monitor = monitor;
    e.detail = monitor ? tr("Remote Monitor") : vdMode == 1 ? tr("Virtual Display") : tr("Desktop");
    e.appName = appName;
    e.vdMode = vdMode;
    e.resume = resume;
    m_Entries.insert(key, e);
    qInfo() << "Session windows: started a window for" << key << "pid" << pid << (resume ? "(resume)" : replace ? "(replace)" : "");
    m_StartWatch->start();
    bump();
    return true;
}

bool SessionWindows::isOpen(const QString& uuid) const { return m_Entries.contains(uuid); }

QString SessionWindows::detail(const QString& uuid) const { return m_Entries.value(uuid).detail; }

bool SessionWindows::isEnding(const QString& uuid) const { return m_Entries.value(uuid).ending; }

bool SessionWindows::isVirtual(const QString& uuid) const
{
    const auto it = m_Entries.constFind(uuid);
    return it != m_Entries.constEnd() && (it->vdMode == 1 || it->detail.startsWith(tr("Virtual Display")));
}

void SessionWindows::send(const QString& uuid, const QByteArray& json)
{
    auto it = m_Entries.find(uuid);
    if (it == m_Entries.end() || !it->socket) return;
    it->socket->write(json + '\n');
    it->socket->flush();
}

void SessionWindows::show(const QString& uuid)
{
    auto it = m_Entries.constFind(uuid);
    if (it == m_Entries.constEnd() || !it->socket) return;
#ifdef Q_OS_WIN32
    // The foreground belongs to us (the click): pass it on to the session's process.
    if (it->pid) AllowSetForegroundWindow(DWORD(it->pid));
    send(uuid, R"({"t":"raise"})");
#elif defined(PD_KWINDOWSYSTEM)
    // Wayland: a window takes the focus only with a token from the window the user is using.
    // Asked for from a session window's menu, that window sent its own token: use it.
    if (!m_RequestToken.isEmpty() && m_RequestTokenAge.isValid() && m_RequestTokenAge.elapsed() < 5000) {
        QJsonObject o { { QStringLiteral("t"), QStringLiteral("raise") }, { QStringLiteral("token"), m_RequestToken } };
        m_RequestToken.clear();
        send(uuid, QJsonDocument(o).toJson(QJsonDocument::Compact));
        return;
    }
    QWindow* window = QGuiApplication::focusWindow();
    if (!window) { const auto all = QGuiApplication::topLevelWindows(); if (!all.isEmpty()) window = all.first(); }
    if (window && QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        const QString id = uuid;
        KWaylandExtras::xdgActivationToken(window, QStringLiteral("local.phasedesk.PhaseDesk"))
            .then(this, [this, id](const QString& token) {
                QJsonObject o { { QStringLiteral("t"), QStringLiteral("raise") }, { QStringLiteral("token"), token } };
                send(id, QJsonDocument(o).toJson(QJsonDocument::Compact));
            });
        return;
    }
    send(uuid, R"({"t":"raise"})");
#else
    send(uuid, R"({"t":"raise"})");
#endif
}

void SessionWindows::end(const QString& uuid)
{
    endMonitorOf(uuid);
    auto it = m_Entries.find(uuid);
    if (it == m_Entries.end() || !it->socket || it->ending) return;
    it->ending = true;
    send(uuid, R"({"t":"end"})");
    bump();
}

void SessionWindows::onNewConnection()
{
    while (QLocalSocket* socket = m_Server->nextPendingConnection()) {
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]() {
            while (socket->canReadLine()) onLine(socket, socket->readLine().trimmed());
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket]() {
            // A window that reports and quits at once ("failed", then gone) can close before
            // its last lines were read: read them first, or it would look like a crash.
            while (socket->canReadLine()) onLine(socket, socket->readLine().trimmed());
            drop(socket);
            socket->deleteLater();
        });
    }
}

void SessionWindows::schedulePushState()
{
    if (m_PushPending) return;
    m_PushPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_PushPending = false;
        pushState();
    });
}

void SessionWindows::pushState()
{
    for (auto it = m_Entries.constBegin(); it != m_Entries.constEnd(); ++it) {
        if (!it->socket) continue;
        const QString host = isMonitorKey(it.key()) ? it.key().chopped(8) : it.key();
        const auto monitor = m_Entries.constFind(monitorKey(host));
        const auto main = m_Entries.constFind(host);
        const QJsonObject o { { QStringLiteral("t"), QStringLiteral("state") },
                              { QStringLiteral("monitor"), monitor != m_Entries.constEnd() && !monitor->ending },
                              { QStringLiteral("main"), main != m_Entries.constEnd() && !main->ending } };
        it->socket->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
        it->socket->flush();
    }
}

void SessionWindows::onLine(QLocalSocket* socket, const QByteArray& line)
{
    const QJsonObject o = QJsonDocument::fromJson(line).object();
    const QString t = o.value(QStringLiteral("t")).toString();
    if (t == QLatin1String("request")) {
        for (auto it = m_Entries.constBegin(); it != m_Entries.constEnd(); ++it) {
            if (it->socket != socket) continue;
            const QString host = isMonitorKey(it.key()) ? it.key().chopped(8) : it.key();
            // The session window's own activation token: show() hands it on, since a token
            // from this (unfocused) window would not bring the other window forward.
            m_RequestToken = o.value(QStringLiteral("token")).toString();
            m_RequestTokenAge.start();
            emit requested(host, o.value(QStringLiteral("what")).toString());
            return;
        }
        return;
    }
    if (t == QLatin1String("size")) {
        for (auto it = m_Entries.begin(); it != m_Entries.end(); ++it) {
            if (it->socket != socket) continue;
            const QString base = it->detail.section(QStringLiteral(" · "), 0, 0);
            it->detail = QStringLiteral("%1 · %2 × %3").arg(base).arg(o.value(QStringLiteral("w")).toInt()).arg(o.value(QStringLiteral("h")).toInt());
            bump();
        }
        return;
    }
    if (t == QLatin1String("stage") || t == QLatin1String("shown")) {
        for (auto it = m_Entries.begin(); it != m_Entries.end(); ++it) {
            if (it->socket != socket) continue;
            if (t == QLatin1String("shown")) {
                it->shown = true;
                return;
            }
            // Further along: its limit starts again, at the length this step may take.
            it->stage = o.value(QStringLiteral("s")).toString();
            it->stageName = o.value(QStringLiteral("name")).toString();
            if (it->stage == QLatin1String("answered")) it->hostAnswered = true;
            if (it->launchedMs) it->launchedMs = QDateTime::currentMSecsSinceEpoch();
            return;
        }
        return;
    }
    if (t == QLatin1String("connected") || t == QLatin1String("failed") || t == QLatin1String("bye")) {
        for (auto it = m_Entries.begin(); it != m_Entries.end(); ++it) {
            if (it->socket != socket) continue;
            if (t == QLatin1String("connected")) {
                // Watchers act on it (Open Desktop and Remote Monitor opens the monitor now).
                it->connected = true;
                bump();
            }
            else if (t == QLatin1String("bye")) {
                it->bye = true;
            }
            else {
                // The window closes after this; its card shows why, with what can be done.
                it->reported = true;
                const bool confirm = o.value(QStringLiteral("confirm")).toBool();
                setProblem(it.key(), confirm ? QStringLiteral("confirm")
                                             : it->connected ? QStringLiteral("lost") : QStringLiteral("error"),
                           o.value(QStringLiteral("text")).toString());
                m_Problems[it.key()].appName = it->appName;
                m_Problems[it.key()].vdMode = it->vdMode;
                bump();
            }
            return;
        }
        return;
    }
    if (t != QLatin1String("hello")) return;
    const QString uuid = o.value(QStringLiteral("uuid")).toString();
    if (uuid.isEmpty()) return;
    // A window this main window did not start (it was opened again while sessions ran): it
    // is already streaming, so no limit applies.
    const bool known = m_Entries.contains(uuid);
    Entry& e = m_Entries[uuid];
    if (!known) e.connected = true;
    e.socket = socket;
    e.pid = o.value(QStringLiteral("pid")).toInteger();
    e.startedMs = 0;
    const int vd = o.value(QStringLiteral("vd")).toInt(-1);
    e.monitor = isMonitorKey(uuid);
    e.detail = e.monitor ? tr("Remote Monitor") : vd == 1 ? tr("Virtual Display") : tr("Desktop");
    bump();
}

void SessionWindows::drop(QLocalSocket* socket)
{
    for (auto it = m_Entries.begin(); it != m_Entries.end(); ++it) {
        if (it->socket != socket && (it->socket || it->startedMs)) continue;
        const QString uuid = it.key();
        const Entry e = *it;
        m_Entries.erase(it);
        endMonitorOf(uuid);
        bool leftRunning = false;
        // Gone without saying it ended or why it failed: it crashed, or was killed.
        if (e.socket == socket && !e.bye && !e.reported && !e.ending) {
            qInfo() << "Session windows: window for" << uuid << "closed unexpectedly";
            setProblem(uuid, QStringLiteral("crashed"));
            m_Problems[uuid].appName = e.appName.isEmpty() ? QStringLiteral("Desktop") : e.appName;
            m_Problems[uuid].vdMode = e.vdMode;
            // A session that was streaming is left running on the host, with its display.
            leftRunning = e.connected;
        }
        // Gone before its first picture, in whatever way (it failed, was cancelled, crashed):
        // the session the host started for it never worked, and its virtual display would keep
        // the computer's own screen off until it times out.
        if (e.socket == socket && e.hostAnswered && !e.shown) leftRunning = true;
        if (leftRunning && !e.monitor) {
            qInfo() << "Session windows: window for" << uuid << "left its session on the host"
                    << (e.shown ? "(it was streaming)" : "(no picture was ever shown)") << "- ending it there";
            emit leftOnHost(uuid);
        }
        bump();
        return;
    }
}
