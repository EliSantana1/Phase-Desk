#pragma once

#include <QByteArray>
#include <QSslCertificate>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <mutex>

#include "backend/nvaddress.h"

class QThread;

/**
 * The clipboard shared with the host while a session runs, over the host's /actions/clipboard
 * (Apollo and Vibepollo; text only). Works the same on Linux and Windows: the clipboard here is
 * read and written through SDL, on the session's own thread; the host is asked on a worker
 * thread so the session never waits for the network.
 *
 * - Here → host: when the session window gets focus, and when the clipboard changes while it
 *   has focus, the text here is sent if it is new. "New" means neither what both sides already
 *   have nor what this side last had, so a text written here on the host's behalf, or a copy
 *   that could not be written here (see below), is never sent back over a newer copy there.
 * - Host → here: while the session window has focus, the host is asked once a second and a new
 *   text is put on this clipboard. Only while focused: on Wayland, only the focused window may
 *   set the clipboard, so a copy made on the host in the last second before switching away may
 *   not arrive.
 * - What the host had before the session is not taken; what was copied here since the last
 *   exchange is sent at the first focus.
 *
 * The host must allow it for this computer ("Read clipboard" and "Set clipboard"). If it does
 * not, or does not offer it, the sharing stops for the session and says so once.
 *
 * ⚠️ Clipboard content is never logged, at any level: lengths and outcomes only.
 */
class HostClipboard
{
public:
    static constexpr int MaxBytes = 1024 * 1024;

    HostClipboard(const NvAddress& address, uint16_t httpsPort, const QSslCertificate& serverCert);
    ~HostClipboard();

    // All on the session's thread.
    void onFocusGained();
    void onFocusLost();
    void onClipboardUpdate();

    /** Every wake of the session loop: applies what came from the host. Cheap. */
    void poll();

    /** A message to show once in the session corner, or empty. */
    QString takeNotice();
    // Text this app put on the local clipboard itself: known, so never sent to the host.
    void markLocal(const QByteArray& text);

private:
    bool sendLocalIfNew();
    void applyIncoming();
    void worker(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert);
    void stopWith(const QString& notice, const char* reason);

    // Session thread only.
    QByteArray m_Synced;      // what both sides are known to have
    QByteArray m_LocalSeen;   // what this clipboard last held, as far as we know
    bool m_Focused = false;

    // Shared with the worker, under m_Lock.
    std::mutex m_Lock;
    std::condition_variable m_Wake;
    bool m_Quit = false;
    bool m_PollHost = false;
    bool m_HaveOutgoing = false;
    QByteArray m_Outgoing;
    bool m_HaveIncoming = false;
    QByteArray m_Incoming;
    QString m_Notice;
    std::atomic<bool> m_Stopped { false };

    QThread* m_Thread = nullptr;
};
