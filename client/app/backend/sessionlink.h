#pragma once

#include <QObject>
#include <QString>

#include <atomic>

class QThread;
class Session;

/**
 * The session window's side of SessionWindows: started by the main window with PD_SESSION_IPC
 * set, it tells the main window which host it is for and stays connected while it runs, and
 * follows its two orders, come to the front and end.
 *
 * ⚠️ It runs on a thread of its own: while a session streams, the Qt event loop of this process
 * is paused (the SDL loop owns the main thread), and the main window must still be heard.
 * Everything it does from there is safe off the main thread: Session::requestEnd() and
 * Session::requestRaise() only push SDL events.
 */
class SessionLink : public QObject
{
    Q_OBJECT

public:
    // Null unless this process was started as a session window.
    static SessionLink* createFromEnvironment(const QString& hostUuid, QObject* parent);

    void setSession(Session* session);

    // -1, 0 or 1 (PD_SESSION_VD): the display the main window asked for.
    int vdMode() const { return m_VdMode; }

    /**
     * Tells the main window how this session is going, so its card can say it: "connected"
     * (the host answered and the stream is up), "failed" (with the message, and whether the
     * host asks to confirm closing what runs there). The main window watches for these: a
     * window that says nothing within its limit, or goes away without saying goodbye, is
     * reported on the card. Waits until the line is written, so it is safe right before
     * quitting. False when the main window isn't listening (it was closed): the caller then
     * shows the message itself.
     */
    Q_INVOKABLE bool report(const QString& type, const QString& text = QString(), bool confirm = false);

    /**
     * Tells the main window that the starting session has got further, so its limit for a
     * window that stopped answering starts again, at the length this step may take: "link"
     * (preparing the connection), "launch" (asked the computer to start the session),
     * "answered" (it did), "connect" (a connection step; name says which). Callable from any
     * thread but the link's own.
     */
    bool progress(const QString& stage, const QString& name = QString());

    // The link of this process, if it is a session window started by the main window.
    static SessionLink* current() { return s_Current; }
    // This window streams a Remote Monitor (its key is "<uuid>#monitor").
    bool isMonitorWindow() const { return m_Uuid.endsWith(QLatin1String("#monitor")); }
    // What the main window last said is open for this computer.
    bool monitorOpen() const { return m_MonitorOpen.load(); }
    bool mainOpen() const { return m_MainOpen.load(); }
    // Asks the main window to act for this computer: "openMonitor", "endMonitor", "showMain".
    // token: an activation token from this session's window, for the window the request
    // brings forward (Wayland gives the focus only to a window handed such a token).
    bool request(const QString& what, const QString& token = QString());

signals:
    // Queued to the main thread: bring the (not yet streaming) window to the front.
    void raiseRequested(const QString& token);

private:
    SessionLink(const QString& server, const QString& uuid, int vdMode, QObject* parent);
    void run();
    void handle(const QByteArray& line);

    QString m_Server;
    QString m_Uuid;
    int m_VdMode;
    bool send(const QByteArray& line);
    void sayGoodbye();

    QThread* m_Thread = nullptr;
    std::atomic<Session*> m_Session { nullptr };
    std::atomic<bool> m_MonitorOpen { false };
    std::atomic<bool> m_MainOpen { false };
    static SessionLink* s_Current;
    // Set by the link thread once it runs: the object writes go through, and its socket.
    std::atomic<QObject*> m_Worker { nullptr };
    class QLocalSocket* m_Socket = nullptr;
};
