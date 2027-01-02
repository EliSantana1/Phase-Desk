#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>

class QLocalServer;
class QLocalSocket;
class QTimer;
class QQmlEngine;

/**
 * Sessions in their own windows. Every session runs in a separate Phase Desk process that the
 * main window starts ("phase-desk stream <uuid> <app>"), so each one is an ordinary window of
 * its own: moved to any desktop or screen like any other program, and a crash in one leaves the
 * others and the main window running. The sessions report to the main window over a local
 * socket (who they are, that they are still there) and take two orders from it: come to the
 * front, and end.
 *
 * The main window keeps no session of its own any more; the command-line "stream" action still
 * runs one in-process, as before, when started by hand.
 */
class SessionWindows : public QObject
{
    Q_OBJECT
    // Bumped on every change; QML bindings read it to re-evaluate.
    Q_PROPERTY(int revision READ revision NOTIFY changed)

public:
    static SessionWindows* get(QQmlEngine* engine = nullptr);

    // The socket's name, shared by the main window and the sessions it starts.
    static QString serverName();

    // Only the main window listens (main() calls this for a normal start); a session window or
    // a command-line run that happens to load the Computers page must not take the socket.
    static void allowServer() { s_ServerAllowed = true; }

    int revision() const { return m_Revision; }

    // Starts a session window for this host. vdMode: 0 its own display, 1 a virtual display,
    // -1 the host decides. resume: rejoin what the host runs (the card said Resume). replace:
    // close what the host runs and start this (Close It and Connect). False if one is already
    // open or starting for this host.
    Q_INVOKABLE bool launch(const QString& uuid, const QString& appName, int vdMode,
                            bool resume = false, bool replace = false);

    // Remote Monitor: a second window for this host, beside its desktop session, streaming the
    // display the host adds for it. Its key, for isOpen(), show(), end() and the rest, is
    // monitorKey(uuid). appName: the host's name for its Remote Monitor control.
    Q_INVOKABLE bool launchMonitor(const QString& uuid, const QString& appName);
    Q_INVOKABLE QString monitorKey(const QString& uuid) const { return uuid + QStringLiteral("#monitor"); }
    static bool isMonitorKey(const QString& key) { return key.endsWith(QLatin1String("#monitor")); }

    // Why the last session window of this host did not get going, for its card, until the user
    // acts on it: "" (nothing), "confirm" (the host runs another session and asks before
    // closing it), "error" (the host or the connection said no; problemText() says what),
    // "lost" (the same, but the session was already up),
    // "timeout" (the window stopped answering), "crashed" (the window closed without a word).
    Q_INVOKABLE QString problem(const QString& uuid) const;
    Q_INVOKABLE QString problemText(const QString& uuid) const;
    // For "timeout": what the window was doing when it stopped answering ("waiting for the
    // computer to start the session", "starting the stream (RTSP handshake)", ...).
    Q_INVOKABLE QString problemStage(const QString& uuid) const;
    // Try Again / Close It and Connect: the same launch again. resume: what the card shows now.
    Q_INVOKABLE bool retry(const QString& uuid, bool replace, bool resume);
    Q_INVOKABLE void dismiss(const QString& uuid);
    // A session window is open (or starting) for this host.
    Q_INVOKABLE bool isOpen(const QString& uuid) const;
    // Any session window open (an update waits until they are closed).
    Q_INVOKABLE bool anyOpen() const { return !m_Entries.isEmpty(); }
    // "Desktop" or "Virtual Display", for the card.
    Q_INVOKABLE QString detail(const QString& uuid) const;
    Q_INVOKABLE bool isEnding(const QString& uuid) const;
    // The window's stream is up.
    Q_INVOKABLE bool isConnected(const QString& uuid) const { return m_Entries.value(uuid).connected; }
    // The window streams a Virtual Display.
    Q_INVOKABLE bool isVirtual(const QString& uuid) const;
    Q_INVOKABLE void show(const QString& uuid);
    // Ends the session (and the host app) and closes its window.
    Q_INVOKABLE void end(const QString& uuid);

signals:
    void changed();
    // A session window went away and left its session running on the host, with the virtual
    // display that keeps the computer's own screen off: it crashed while streaming, or it never
    // showed a picture (it failed, was given up on, or was cancelled after the host had started
    // the session). The main window ends that session on the host.
    void leftOnHost(const QString& uuid);
    // A Remote Monitor window did not get going, or closed unexpectedly: the main window says
    // why in a message (its computer's card is about the desktop session).
    void monitorFailed(const QString& uuid, const QString& text);
    // A session window's menu asked for something about its computer: "openMonitor",
    // "endMonitor" or "showMain" (open or show the desktop window).
    void requested(const QString& uuid, const QString& what);

private:
    explicit SessionWindows(QObject* parent = nullptr);
    void onNewConnection();
    void onLine(QLocalSocket* socket, const QByteArray& line);
    void drop(QLocalSocket* socket);
    void checkStarting();
    void send(const QString& uuid, const QByteArray& json);
    void setProblem(const QString& uuid, const QString& kind, const QString& text = QString());
    void abortWindow(const QString& uuid);
    // What a window at this stage is doing, in words for the card.
    static QString stageLabel(const QString& stage, const QString& stageName);
    // The desktop window of this host is going or gone: its Remote Monitor goes with it.
    void endMonitorOf(const QString& uuid);
    void bump() { m_Revision++; emit changed(); schedulePushState(); }
    // Tells every session window which of its computer's windows are open, for its menu.
    void pushState();
    // pushState() on the next turn of the event loop, once for any number of changes. Not at
    // once: bump() runs while a window's lines are being read, and writing to a window that has
    // just quit closes its socket under the reader, so the lines it sent last would be lost.
    void schedulePushState();
    bool m_PushPending = false;

    struct Entry {
        QPointer<QLocalSocket> socket;
        qint64 pid = 0;
        QString detail;
        bool monitor = false;
        qint64 startedMs = 0;     // set while starting, before the window reports in
        // The pid comes from startDetached(); the hello confirms it.
        bool ending = false;
        qint64 launchedMs = 0;    // when the user asked, then when the window last got further
        QString stage;            // how far it has got: "", "link", "launch", "answered", "connect"
        QString stageName;        // for "connect": the connection step
        bool hostAnswered = false; // the host started (or rejoined) the session for it
        bool connected = false;   // the stream is up: the limit no longer applies
        bool shown = false;       // its first picture is on screen
        bool reported = false;    // it said why it failed
        bool bye = false;         // it ended in order
        QString appName;
        int vdMode = -1;
        bool resume = false;
    };
    struct Problem {
        QString kind, text, appName, stage, stageName;
        int vdMode = -1;
    };
    QHash<QString, Entry> m_Entries;
    QString m_RequestToken;             // from the last request of a session window's menu
    QElapsedTimer m_RequestTokenAge;
    QHash<QString, Problem> m_Problems;
    QLocalServer* m_Server = nullptr;
    QTimer* m_StartWatch = nullptr;
    static bool s_ServerAllowed;
    int m_Revision = 0;
};
