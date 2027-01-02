#pragma once

#include "nvcomputer.h"
#include "settings/streamingpreferences.h"
#include "settings/compatfetcher.h"

#include <qmdnsengine/server.h>
#include <qmdnsengine/cache.h>
#include <qmdnsengine/browser.h>
#include <qmdnsengine/service.h>
#include <qmdnsengine/resolver.h>

#include <QThread>
#include <QReadWriteLock>
#include <QTimer>
#include <QMutex>
#include <QWaitCondition>
#include <QMap>
#include <QHash>
#include <QSharedPointer>
#include <QWeakPointer>
#include <QVector>

class ComputerManager;

class DelayedFlushThread : public QThread
{
    Q_OBJECT

public:
    DelayedFlushThread(ComputerManager* cm)
        : m_ComputerManager(cm)
    {
        setObjectName("CM Delayed Flush Thread");
    }

    void run();

private:
    ComputerManager* m_ComputerManager;
};

class MdnsPendingComputer : public QObject
{
    Q_OBJECT

public:
    explicit MdnsPendingComputer(const QSharedPointer<QMdnsEngine::Server> server,
                                 const QMdnsEngine::Service& service)
        : m_Hostname(service.hostname()),
          m_Port(service.port()),
          m_ServerWeak(server),
          m_Resolver(nullptr)
    {
        // Start resolving
        resolve();
    }

    virtual ~MdnsPendingComputer()
    {
        delete m_Resolver;
    }

    QString hostname()
    {
        return m_Hostname;
    }

    uint16_t port()
    {
        return m_Port;
    }

private slots:
    void handleResolvedTimeout()
    {
        if (m_Addresses.isEmpty()) {
            if (m_Retries-- > 0) {
                // Try again
                qInfo() << "Resolving" << hostname() << "timed out. Retrying...";
                resolve();
            }
            else {
                qWarning() << "Giving up on resolving" << hostname() << "after repeated failures";
                cleanup();
                emit resolvedHost(this, m_Addresses);
            }
        }
        else {
            Q_ASSERT(!m_Addresses.isEmpty());
            emit resolvedHost(this, m_Addresses);
        }
    }

    void handleResolvedAddress(const QHostAddress& address)
    {
        m_Addresses.push_back(address);
    }

signals:
    void resolvedHost(MdnsPendingComputer*,QVector<QHostAddress>&);

private:
    void cleanup()
    {
        // Delete our resolver, so we're guaranteed that nothing is referencing m_Server.
        delete m_Resolver;
        m_Resolver = nullptr;

        // Now delete our strong reference that we held on behalf of m_Resolver.
        // The server may be destroyed after we make this call.
        m_Server.reset();
    }

    void resolve()
    {
        // Clean up any existing resolver object and server references
        cleanup();

        // Re-acquire a strong reference if the server still exists.
        m_Server = m_ServerWeak.toStrongRef();
        if (!m_Server) {
            return;
        }

        m_Resolver = new QMdnsEngine::Resolver(m_Server.data(), m_Hostname);
        connect(m_Resolver, &QMdnsEngine::Resolver::resolved,
                this, &MdnsPendingComputer::handleResolvedAddress);
        QTimer::singleShot(2000, this, &MdnsPendingComputer::handleResolvedTimeout);
    }

    QByteArray m_Hostname;
    uint16_t m_Port;
    QWeakPointer<QMdnsEngine::Server> m_ServerWeak;
    QSharedPointer<QMdnsEngine::Server> m_Server;
    QMdnsEngine::Resolver* m_Resolver;
    QVector<QHostAddress> m_Addresses;
    int m_Retries = 10;
};

class ComputerPollingEntry
{
public:
    ComputerPollingEntry()
        : m_ActiveThread(nullptr)
    {

    }

    virtual ~ComputerPollingEntry()
    {
        interrupt();

        // interrupt() should have taken care of this
        Q_ASSERT(m_ActiveThread == nullptr);

        for (QThread* thread : std::as_const(m_InactiveList)) {
            thread->wait();
            delete thread;
        }
    }

    bool isActive()
    {
        cleanInactiveList();

        return m_ActiveThread != nullptr;
    }

    void setActiveThread(QThread* thread)
    {
        cleanInactiveList();

        Q_ASSERT(!isActive());
        m_ActiveThread = thread;
    }

    void interrupt()
    {
        cleanInactiveList();

        if (m_ActiveThread != nullptr) {
            // Interrupt the active thread
            m_ActiveThread->requestInterruption();

            // Place it on the inactive list awaiting death
            m_InactiveList.append(m_ActiveThread);

            m_ActiveThread = nullptr;
        }
    }

private:
    void cleanInactiveList()
    {
        QMutableListIterator<QThread*> i(m_InactiveList);

        // Reap any threads that have finished
        while (i.hasNext()) {
            i.next();

            QThread* thread = i.value();
            if (thread->isFinished()) {
                delete thread;
                i.remove();
            }
        }
    }

    QThread* m_ActiveThread;
    QList<QThread*> m_InactiveList;
};

class ComputerManager : public QObject
{
    Q_OBJECT

    friend class PcMonitorThread;
    friend class PendingAddTask;
    friend class PendingPairingTask;
    friend class PendingQuitTask;
    friend class DelayedFlushThread;

public:
    explicit ComputerManager(StreamingPreferences* prefs);

    virtual ~ComputerManager();

    Q_INVOKABLE void startPolling();

    Q_INVOKABLE void stopPollingAsync();

    // Polls one known computer only, with no network search: for a session window or a
    // command-line action, which have one host to reach. Ended by stopPollingAsync() like
    // startPolling(). widenPolling() turns it into the full search (every known computer and
    // mDNS), for a host that is no longer at any address this client knows.
    void startPollingOnly(const QString& uuid);
    void widenPolling();

    Q_INVOKABLE void addNewHostManually(QString address);

    /**
     * Records the host's Tailscale (100.x) endpoint directly on the matching host
     * (no separate clone tile). Persisted; the poller then probes it as a fallback
     * so the active address becomes Tailscale when the LAN path is unreachable.
     * Returns true if a host with that UUID exists and the address was set/changed.
     */
    bool setTailscaleAddress(QString uuid, QString tailscaleIp);

    // The host's stage picture; an empty path clears it. Same shape as setTailscaleAddress
    // above: write under the host's lock, persist, then tell the model to repaint.
    // @p lightTheme: the Light theme's picture rather than the Dark one (13/10/2026).
    bool setStageBackground(QString uuid, QString imagePath, bool lightTheme = false);
    // How opaque the host's card is on Home, in percent (6.0.0). Stored as given: the range
    // is ComputerModel's to enforce, since it is also what the slider is drawn from.
    bool setStageOpacity(QString uuid, int percent);
    // A second MAC for Wake-on-LAN (8.1.0, issue #45): six bytes, or empty to clear. Checked
    // by ComputerModel, which parses what the user typed.
    bool setWakeMacAddress(QString uuid, QByteArray mac);
    // Phase Desk: the default network for a host (empty address = automatic). Persisted.
    bool setPreferredAddress(QString uuid, QString address, quint16 port);

    // See NvComputer::heldAsleep. Set after this client put the host to sleep; cleared by Wake.
    bool setHeldAsleep(QString uuid, bool held);

    // Settings → Video codec: the codec Automatic found for each host (backend/codectest.h),
    // a line per host and kind of stream tested, in name order; empty when none was tested.
    Q_INVOKABLE QString codecTestSummary();

    void addNewHost(NvAddress address, bool mdns, QString name = QString(), NvAddress mdnsIpv6Address = NvAddress());

    // Phase Desk: a paired host lists the other hosts on its home network (NvComputer::pdHosts).
    // Known ones get the listed addresses added to the ones remembered for them; an unknown one
    // is asked directly at each listed address and, when the computer with that id answers,
    // added as a computer that is not paired.
    void pdConsiderListedHosts(const QSharedPointer<NvComputer>& computer);
    void pdAddListedHost(NvAddress address, QString name, QString expectedId, QStringList listedAddresses);

    QString generatePinString();

    void pairHost(QSharedPointer<NvComputer> computer, QString pin);

    void quitRunningApp(QSharedPointer<NvComputer> computer);

    QVector<QSharedPointer<NvComputer>> getComputers();

    void deleteHost(QSharedPointer<NvComputer> computer);

    void renameHost(QSharedPointer<NvComputer> computer, QString name);

    void clientSideAttributeUpdated(QSharedPointer<NvComputer> computer);

signals:
    void computerStateChanged(QSharedPointer<NvComputer> computer);

    void pairingCompleted(QSharedPointer<NvComputer> computer, QString error);

    void computerAddCompleted(QVariant success, QVariant detectedPortBlocking);

    // Phase Desk: an address the user typed is this computer's own; nothing was added.
    void thisComputerRefused();

    void quitAppCompleted(QVariant error);

private slots:
    void handleAboutToQuit();

    void handleComputerStateChanged(QSharedPointer<NvComputer> computer);

    void handlePairingCompleted(QSharedPointer<NvComputer> computer, QString error, quint64 attemptId);

    void handleQuitAppCompleted(QSharedPointer<NvComputer> computer, QString error);

    void handleMdnsServiceResolved(MdnsPendingComputer* computer, QVector<QHostAddress>& addresses);

private:
    void saveHosts();

    void saveHost(QSharedPointer<NvComputer> computer);

    QHostAddress getBestGlobalAddressV6(QVector<QHostAddress>& addresses);

    void startPollingComputer(QSharedPointer<NvComputer> computer);
    void startMdnsLocked();
    void widenPollingLocked();

    QSharedPointer<NvComputer> findHostByServerIdLocked(const QString& serverId) const;

    QSharedPointer<NvComputer> findMatchingLegacyHostLocked(const QString& legacyUuid,
                                                            const NvAddress& address,
                                                            uint16_t httpsPort,
                                                            const QString& verifiedServerId) const;

    StreamingPreferences* m_Prefs;
    int m_PollingRef;
    QString m_PollOnlyUuid;     // set while only this computer is polled (startPollingOnly)
    QReadWriteLock m_Lock;

    // Phase Desk: every address each host announced over mDNS ("ip:port"), by mDNS name.
    // A host on several networks (the local one, ZeroTier, ...) answers on each of them;
    // all of them are remembered, so the local one is known even when another answered first.
    QHash<QString, QStringList> m_PdMdnsAddrs;
    QMutex m_PdMdnsLock;
    QMutex m_PdListedLock;
    QHash<QString, qint64> m_PdListedTried;   // listed id (upper case) -> when it was last asked
public:
    QStringList pdMdnsAddresses(const QString& mdnsName)
    {
        QMutexLocker l(&m_PdMdnsLock);
        return m_PdMdnsAddrs.value(mdnsName.toLower());
    }
private:
    QMap<QString, QSharedPointer<NvComputer>> m_KnownHosts;
    QMap<QString, ComputerPollingEntry*> m_PollEntries;
    QHash<QString, NvComputer> m_LastSerializedHosts; // Protected by m_DelayedFlushMutex
    QSharedPointer<QMdnsEngine::Server> m_MdnsServer;
    QMdnsEngine::Browser* m_MdnsBrowser;
    QVector<MdnsPendingComputer*> m_PendingResolution;
    CompatFetcher m_CompatFetcher;
    DelayedFlushThread* m_DelayedFlushThread;
    QMutex m_DelayedFlushMutex; // Lock ordering: Must never be acquired while holding m_Lock or NvComputer lock
    QWaitCondition m_DelayedFlushCondition;
    bool m_NeedsDelayedFlush;
    quint64 m_NextPairingAttemptId;
    QHash<QString, quint64> m_ActivePairingAttempts;
};
