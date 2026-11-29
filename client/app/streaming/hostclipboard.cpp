#include "hostclipboard.h"

#include "backend/nvhttp.h"
#include "SDL_compat.h"

#include <QDateTime>

#include <chrono>
#include <QNetworkAccessManager>
#include <QThread>

namespace {
// What this clipboard held at the last exchange, across sessions: what was copied here since
// is sent at the next session's first focus, and nothing older is.
QByteArray s_LocalSeen;
}

HostClipboard::HostClipboard(const NvAddress& address, uint16_t httpsPort, const QSslCertificate& serverCert)
    : m_LocalSeen(s_LocalSeen)
{
    m_Thread = QThread::create([this, address, httpsPort, serverCert]() { worker(address, httpsPort, serverCert); });
    m_Thread->setObjectName(QStringLiteral("HostClipboard"));
    m_Thread->start();
}

HostClipboard::~HostClipboard()
{
    {
        std::lock_guard<std::mutex> lock(m_Lock);
        m_Quit = true;
    }
    m_Wake.notify_all();
    // At most one request (3 s) is in flight.
    m_Thread->wait(5000);
    delete m_Thread;
}

void HostClipboard::onFocusGained()
{
    m_Focused = true;
    {
        std::lock_guard<std::mutex> lock(m_Lock);
        m_PollHost = true;
    }
    m_Wake.notify_all();

    // Copied here while away: newer than anything the host sent meanwhile, which is dropped.
    if (sendLocalIfNew()) {
        std::lock_guard<std::mutex> lock(m_Lock);
        m_HaveIncoming = false;
        m_Incoming.clear();
    }
    else {
        applyIncoming();
    }
}

void HostClipboard::onFocusLost()
{
    m_Focused = false;
    std::lock_guard<std::mutex> lock(m_Lock);
    m_PollHost = false;
}

void HostClipboard::onClipboardUpdate()
{
    if (m_Focused)
        sendLocalIfNew();
}

void HostClipboard::poll()
{
    if (m_Focused)
        applyIncoming();
}

void HostClipboard::markLocal(const QByteArray& text)
{
    m_LocalSeen = text;
    s_LocalSeen = text;
}

QString HostClipboard::takeNotice()
{
    std::lock_guard<std::mutex> lock(m_Lock);
    QString notice = m_Notice;
    m_Notice.clear();
    return notice;
}

bool HostClipboard::sendLocalIfNew()
{
    if (m_Stopped || !SDL_HasClipboardText())
        return false;

    char* text = SDL_GetClipboardText();
    if (text == nullptr)
        return false;
    QByteArray local(text);
    SDL_free(text);

    if (local.isEmpty() || local == m_LocalSeen)
        return false;
    m_LocalSeen = local;
    s_LocalSeen = local;
    if (local == m_Synced)
        return false;

    if (local.size() > MaxBytes) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Shared clipboard: %d bytes copied here, too large to send",
                    (int)local.size());
        std::lock_guard<std::mutex> lock(m_Lock);
        m_Notice = QObject::tr("Copied text is too large to send to the host");
        return false;
    }

    m_Synced = local;
    {
        std::lock_guard<std::mutex> lock(m_Lock);
        m_Outgoing = local;
        m_HaveOutgoing = true;
    }
    m_Wake.notify_all();
    return true;
}

void HostClipboard::applyIncoming()
{
    QByteArray incoming;
    {
        std::lock_guard<std::mutex> lock(m_Lock);
        if (!m_HaveIncoming)
            return;
        incoming = m_Incoming;
        m_HaveIncoming = false;
        m_Incoming.clear();
    }
    if (incoming == m_Synced)
        return;

    m_Synced = incoming;
    if (SDL_SetClipboardText(incoming.constData()) == 0) {
        m_LocalSeen = incoming;
        s_LocalSeen = incoming;
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Shared clipboard: %d bytes from the host", (int)incoming.size());
    }
    else {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Shared clipboard: could not write it here: %s", SDL_GetError());
    }
}

void HostClipboard::stopWith(const QString& notice, const char* reason)
{
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Shared clipboard: stopped for this session (%s)", reason);
    m_Stopped = true;
    std::lock_guard<std::mutex> lock(m_Lock);
    m_Notice = notice;
    m_HaveOutgoing = false;
    m_HaveIncoming = false;
}

void HostClipboard::worker(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert)
{
    QNetworkAccessManager nam;
    NvHTTP http(address, httpsPort, serverCert, true, &nam);

    bool baseline = true;      // the first answer is only where the host stands
    bool answered = false;
    QByteArray lastHost;
    auto nextAsk = std::chrono::steady_clock::now();
    const QString notOffered = QObject::tr("This host doesn't share its clipboard");

    while (!m_Stopped) {
        QByteArray outgoing;
        bool haveOutgoing = false;
        bool ask = false;
        {
            std::unique_lock<std::mutex> lock(m_Lock);
            // Asleep until there is something to do: a copy to send, the next ask while this
            // window has the focus, the focus coming back, or the end.
            if (m_PollHost)
                m_Wake.wait_until(lock, nextAsk, [this] { return m_Quit || m_HaveOutgoing || !m_PollHost; });
            else
                m_Wake.wait(lock, [this] { return m_Quit || m_HaveOutgoing || m_PollHost; });
            if (m_Quit)
                break;
            if (m_HaveOutgoing) {
                outgoing = m_Outgoing;
                haveOutgoing = true;
                m_HaveOutgoing = false;
                m_Outgoing.clear();
            }
            ask = m_PollHost && std::chrono::steady_clock::now() >= nextAsk;
        }

        if (haveOutgoing) {
            const int status = http.clipboardRequest(true, outgoing, MaxBytes, 3000);
            if (status == 200) {
                // The host has it now: when it reads it back, that is not a new copy there.
                lastHost = outgoing;
                baseline = false;
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Shared clipboard: %d bytes sent to the host", (int)outgoing.size());
            }
            else if (status == 401) {
                stopWith(QObject::tr("Clipboard sharing is off for this computer in the host's settings"), "not allowed by the host");
            }
            else if (status == 404 || status == 405 || status == 500) {
                stopWith(notOffered, status == 500 ? "the host could not set its clipboard" : "not offered by the host");
            }
            else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Shared clipboard: sending failed (HTTP %d)", status);
            }
        }

        if (ask && !m_Stopped) {
            nextAsk = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            QByteArray text;
            const int status = http.clipboardRequest(false, text, MaxBytes, 3000);
            if (!answered) {
                answered = true;
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Shared clipboard: the host answers HTTP %d", status);
            }
            if (status == 200) {
                if (baseline) {
                    lastHost = text;
                    baseline = false;
                }
                else if (text != lastHost) {
                    lastHost = text;
                    if (!text.isEmpty() && text.size() <= MaxBytes) {
                        std::lock_guard<std::mutex> lock(m_Lock);
                        m_Incoming = text;
                        m_HaveIncoming = true;
                    }
                }
            }
            else if (status == 401) {
                stopWith(QObject::tr("Clipboard sharing is off for this computer in the host's settings"), "not allowed by the host");
            }
            else if (status == 404 || status == 405) {
                stopWith(notOffered, "not offered by the host");
            }
            // 403 (session not registered yet) and network errors: asked again in a second.
        }
    }
}
