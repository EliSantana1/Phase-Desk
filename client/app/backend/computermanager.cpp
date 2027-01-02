#include "computermanager.h"
#include "boxartmanager.h"
#include "codectest.h"
#include "identitymanager.h"
#include "nvhttp.h"
#include "nvpairingmanager.h"
#include "../settings/appsettings.h"
#include "../settings/playtime.h"
#include "pdnetwork.h"

#include <Limelight.h>
#include <QtEndian>

#include <QStringList>
#include <QThread>
#include <QThreadPool>
#include <QRunnable>
#include <QScopedPointer>
#include <QSet>
#include <QSettings>

#include <algorithm>
#include <QCoreApplication>
#include <QSslCertificate>
#include <QSslError>
#include <QUrl>
#include <QDateTime>
#include <QHostAddress>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

#define SER_HOSTS "hosts"
#define SER_HOSTS_BACKUP "hostsbackup"

#define IDENTITY_POLL_TIMEOUT_MS 2000
#define IDENTITY_ADD_TIMEOUT_MS 5000

struct ServerIdentityDeleter
{
    static inline void cleanup(PSERVER_IDENTITY id)
    {
        LiFreeServerIdentity(id);
    }
};

struct VerifiedServerIdentity
{
    QString serverId;
    bool valid = false;
    int status = LI_SID_FAILED;
};

static VerifiedServerIdentity fetchVerifiedServerIdentity(const NvAddress& address,
                                                          uint16_t httpsPort,
                                                          uint32_t timeoutMs)
{
    VerifiedServerIdentity out;
    PSERVER_IDENTITY rawId = nullptr;
    QByteArray addrUtf8 = address.address().toUtf8();
    QByteArray clientCertPem = IdentityManager::get()->getCertificate();
    QByteArray clientKeyPem = IdentityManager::get()->getPrivateKey();

    SERVER_IDENTITY_CONFIG config = {};
    config.address = addrUtf8.constData();
    config.httpsPort = httpsPort;
    config.timeoutMs = timeoutMs;
    config.clientCertPem = clientCertPem.constData();
    config.clientKeyPem = clientKeyPem.constData();

    out.status = LiFetchServerIdentity(&config, &rawId);
    QScopedPointer<SERVER_IDENTITY, ServerIdentityDeleter> id(rawId);

    if (out.status == LI_SID_OK && id && id->serverId != nullptr) {
        out.serverId = QString::fromUtf8(id->serverId);
        out.valid = true;
        return out;
    }

    if (out.status == LI_SID_VERIFY_TRUST && id && id->serverId != nullptr && id->peerCertChainPem != nullptr) {
        QList<QSslCertificate> chain = QSslCertificate::fromData(QByteArray(id->peerCertChainPem));
        if (chain.isEmpty()) {
            qWarning() << "Failed to parse peer certificate chain for" << address.address();
            return out;
        }

        // Verify CA chain trust, validity dates, and hostname match against the OS trust store
        QList<QSslError> errors = QSslCertificate::verify(chain, address.address());
        if (!errors.isEmpty()) {
            qWarning() << "CA trust verification failed for" << address.address() << ":" << errors;
            return out;
        }

        out.serverId = QString::fromUtf8(id->serverId);
        out.valid = true;
        return out;
    }

    return out;
}

static bool legacyPairedCertMatchesIdentity(const QSslCertificate& savedCert,
                                            const NvAddress& address,
                                            uint16_t httpsPort,
                                            const QString& verifiedServerId)
{
    if (savedCert.isNull()) {
        return true;
    }

    QByteArray certPem = savedCert.toPem();
    QByteArray addrUtf8 = address.address().toUtf8();
    PSERVER_IDENTITY rawLegacyId = nullptr;
    int status = LiComputeServerIdentityFromCert(certPem.constData(),
                                                 addrUtf8.constData(),
                                                 httpsPort,
                                                 &rawLegacyId);
    QScopedPointer<SERVER_IDENTITY, ServerIdentityDeleter> legacyId(rawLegacyId);

    return (status == LI_SID_OK || status == LI_SID_VERIFY_TRUST) &&
           legacyId &&
           legacyId->serverId != nullptr &&
           QString::fromUtf8(legacyId->serverId) == verifiedServerId;
}

class PcMonitorThread : public QThread
{
    Q_OBJECT

#define TRIES_BEFORE_OFFLINING 2
#define POLLS_PER_APPLIST_FETCH 10

public:
    PcMonitorThread(ComputerManager* computerManager, QSharedPointer<NvComputer> computer)
        : m_ComputerManager(computerManager),
          m_Computer(computer)
    {
        setObjectName("Polling thread for " + computer->name);
    }

private:
    bool tryPollComputer(QNetworkAccessManager* nam, NvAddress address, bool& changed)
    {
        QString computerUuid;
        QString computerName;
        QString serverId;
        QSslCertificate serverCert;
        bool isNvidiaServerSoftware;
        uint16_t httpsPort;
        {
            QReadLocker lock(&m_Computer->lock);
            computerUuid = m_Computer->uuid;
            computerName = m_Computer->name;
            serverId = m_Computer->serverId;
            serverCert = m_Computer->serverCert;
            isNvidiaServerSoftware = m_Computer->isNvidiaServerSoftware;
            httpsPort = (m_Computer->state == NvComputer::CS_ONLINE && address == m_Computer->activeAddress)
                            ? m_Computer->activeHttpsPort
                            : 0;
        }

        bool isCaTrusted = NvComputer::isCaTrustedServerId(serverId);
        NvHTTP http(address, httpsPort, serverCert, !isNvidiaServerSoftware, nam, isCaTrusted);

        QString serverInfo;
        try {
            serverInfo = http.getServerInfo(NvHTTP::NvLogLevel::NVLL_NONE, true);
        } catch (...) {
            return false;
        }

        // NB: this constructor sits OUTSIDE the try above — upstream shape, kept — so an
        // exception here escapes the polling thread entirely rather than returning false.
        NvComputer newState(http, serverInfo);

        if (serverId.isEmpty()) {
            // Unmigrated legacy host: verify legacy uniqueid once, then migrate to the new identity
            if (newState.legacyUniqueId != computerUuid) {
                qInfo() << "Found unexpected PC" << newState.name << "looking for" << computerName;
                return false;
            }

            uint16_t verifiedHttpsPort = http.httpsPort();
            VerifiedServerIdentity verified = fetchVerifiedServerIdentity(address, verifiedHttpsPort, IDENTITY_POLL_TIMEOUT_MS);
            if (!verified.valid) {
                return false;
            }

            if (!legacyPairedCertMatchesIdentity(serverCert, address, verifiedHttpsPort, verified.serverId)) {
                qWarning() << "Saved legacy certificate for" << computerName
                           << "does not match verified identity at" << address.toString();
                return false;
            }

            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                QSharedPointer<NvComputer> owner = m_ComputerManager->findHostByServerIdLocked(verified.serverId);
                if (owner && owner != m_Computer) {
                    QReadLocker ownerLock(&owner->lock);
                    qWarning() << "Refusing to migrate" << computerName
                               << "to server ID already owned by" << owner->name;
                    return false;
                }
            }

            if (NvComputer::isCaTrustedServerId(verified.serverId)) {
                // Re-verify over OS-CA-trusted HTTPS so we don't accept stale pinned-cert or HTTP-only state
                http.setPreferHttps(true);
                http.setServerCert(QSslCertificate());
                try {
                    serverInfo = http.getServerInfo(NvHTTP::NvLogLevel::NVLL_NONE, true);
                } catch (...) {
                    return false;
                }
                newState = NvComputer(http, serverInfo);
                if (newState.legacyUniqueId != computerUuid) {
                    return false;
                }
                if (newState.activeHttpsPort != verifiedHttpsPort) {
                    qWarning() << "HTTPS serverinfo reported unexpected HttpsPort" << newState.activeHttpsPort
                               << "while migrating CA-trusted host" << computerName
                               << "(expected" << verifiedHttpsPort << ")";
                    return false;
                }
            }

            newState.serverId = verified.serverId;

            // Serialize legacy migration under m_Lock (write) so concurrent polling or
            // PendingAddTask calls cannot create duplicate serverIds or disagree on identity.
            QWriteLocker lock(&m_ComputerManager->m_Lock);
            if (m_ComputerManager->m_KnownHosts.value(computerUuid) != m_Computer) {
                return false;
            }

            QSharedPointer<NvComputer> owner = m_ComputerManager->findHostByServerIdLocked(verified.serverId);
            if (owner && owner != m_Computer) {
                QReadLocker ownerLock(&owner->lock);
                qWarning() << "Refusing to migrate" << computerName
                           << "to server ID already owned by" << owner->name;
                return false;
            }

            QString currentServerId;
            QSslCertificate currentServerCert;
            {
                QReadLocker computerLock(&m_Computer->lock);
                currentServerId = m_Computer->serverId;
                currentServerCert = m_Computer->serverCert;
            }

            if (!currentServerId.isEmpty() && currentServerId != verified.serverId) {
                qWarning() << "Host" << computerName << "was already migrated to a different server ID"
                           << currentServerId << "(expected" << verified.serverId << ")";
                return false;
            }

            if (currentServerId.isEmpty() && currentServerCert != serverCert &&
                !legacyPairedCertMatchesIdentity(currentServerCert, address, verifiedHttpsPort, verified.serverId)) {
                qWarning() << "Saved legacy certificate for" << computerName
                           << "changed and no longer matches verified identity at" << address.toString();
                return false;
            }

            changed = m_Computer->update(newState);
            if (currentServerId.isEmpty()) {
                qInfo() << "Migrated host" << computerName << "to server ID" << verified.serverId;
            }
            return true;
        }
        else if (isCaTrusted) {
            if (newState.activeHttpsPort != http.httpsPort()) {
                qWarning() << "HTTPS serverinfo reported unexpected HttpsPort" << newState.activeHttpsPort
                           << "for CA-trusted host" << computerName
                           << "(expected" << http.httpsPort() << ")";
                return false;
            }

            if (httpsPort == 0) {
                // For CA-trusted hosts, verify the CA identity whenever we rediscovered the HTTPS port
                // (startup, offline->online, or switching addresses). Steady-state polls on the active
                // address rely on NvHTTP's strict OS CA + hostname verification.
                VerifiedServerIdentity verified = fetchVerifiedServerIdentity(address, http.httpsPort(), IDENTITY_POLL_TIMEOUT_MS);
                if (!verified.valid || verified.serverId != serverId) {
                    qInfo() << "Found unexpected PC" << newState.name << "looking for" << computerName;
                    return false;
                }
            }

            newState.serverId = serverId;
        }
        else if (serverCert.isNull()) {
            // Unpaired self-signed host: prove private-key possession matches our stored SPKI serverId
            VerifiedServerIdentity verified = fetchVerifiedServerIdentity(address, http.httpsPort(), IDENTITY_POLL_TIMEOUT_MS);
            if (!verified.valid || verified.serverId != serverId) {
                qInfo() << "Found unexpected PC" << newState.name << "looking for" << computerName;
                return false;
            }

            newState.serverId = serverId;
        }
        else {
            // Paired self-signed host: NvHTTP enforced pinned serverCert over HTTPS (no HTTP fallback on TLS error)
            newState.serverId = serverId;
        }

        changed = m_Computer->update(newState);
        return true;
    }

    bool updateAppList(QNetworkAccessManager* nam, bool& changed)
    {
        NvHTTP http(m_Computer.data(), nam);

        QVector<NvApp> appList;

        try {
            appList = http.getAppList();
            if (appList.isEmpty()) {
                return false;
            }
        } catch (...) {
            return false;
        }

        QWriteLocker lock(&m_Computer->lock);
        changed = m_Computer->updateAppList(appList);
        return true;
    }

    void run() override
    {
        // Reduce the power and performance impact of our
        // computer status polling while it's running.
        setPriority(QThread::LowPriority);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        setServiceLevel(QThread::QualityOfService::Eco);
#endif

        // Share the QNetworkAccessManager to conserve resources when polling.
        // Each instance creates a worker thread, so sharing them ensures that
        // we are not spamming a new thread for every single polling attempt.
        //
        // Since QThread inherit the priority of the current thread, this also
        // ensures that the NAM's worker thread will inherit our lower priority.
        QNetworkAccessManager nam;

        // Always fetch the applist the first time
        int pollsSinceLastAppListFetch = POLLS_PER_APPLIST_FETCH;
        while (!isInterruptionRequested()) {
            // Put to sleep by this client (NvComputer::heldAsleep): not one packet until Wake.
            // A serverinfo poll is a TCP connection, and its SYN is exactly what a sleeping NIC
            // with "wake on pattern match" wakes up for. The host is shown offline meanwhile.
            // Nor is the computer this runs on, which an older saved list can hold under an id it
            // no longer has: it is never shown, and every poll logged "Found unexpected PC".
            bool held, self;
            {
                QReadLocker lock(&m_Computer->lock);
                held = m_Computer->heldAsleep;
                self = m_Computer->isThisComputer();
            }
            if (self) {
                for (int i = 0; i < 30 && !isInterruptionRequested(); i++) {
                    QThread::msleep(100);
                }
                continue;
            }
            if (held) {
                if (m_Computer->state != NvComputer::CS_OFFLINE) {
                    qInfo() << m_Computer->name << "is held asleep: not polling it until Wake";
                    m_Computer->state = NvComputer::CS_OFFLINE;
                    emit computerStateChanged(m_Computer);
                }
                for (int i = 0; i < 10 && !isInterruptionRequested(); i++) {
                    QThread::msleep(100);
                }
                continue;
            }

            bool stateChanged = false;
            bool online = false;
            bool wasOnline;
            {
                QReadLocker lock(&m_Computer->lock);
                wasOnline = m_Computer->state == NvComputer::CS_ONLINE;
            }
            for (int i = 0; i < (wasOnline ? TRIES_BEFORE_OFFLINING : 1) && !online; i++) {
                for (auto& address : m_Computer->uniqueAddresses()) {
                    if (isInterruptionRequested()) {
                        return;
                    }

                    if (tryPollComputer(&nam, address, stateChanged)) {
                        if (!wasOnline) {
                            QReadLocker lock(&m_Computer->lock);
                            qInfo() << m_Computer->name << "is now online at" << m_Computer->activeAddress.toString();
                        }
                        online = true;
                        break;
                    }
                }
            }

            // LAN-preferred recovery: if we came online over the Tailscale endpoint but a
            // LAN address is known, probe it and switch back when it answers. Tailscale
            // reaches the host from everywhere (including at home), so the "first address
            // that answers wins" poller above would otherwise stay pinned to the slower
            // 100.x path until an app restart. Skipped when the user explicitly forced
            // Tailscale for this host (Open on Tailscale) or for pinned legacy clones.
            // Reading the fields without a lock is safe here for the same reason as the
            // offline check below: we're on the only thread that writes them.
            //
            // ⚠️ The last condition is a guard, not an optimisation: if the LAN slot ever holds
            // the Tailscale address itself, the probe below "succeeds" on the address we are
            // already on, changes nothing, and logs a move back to LAN on every poll forever.
            if (online && !m_Computer->preferTailscaleAddress && !m_Computer->isAddressPinned &&
                    !m_Computer->tailscaleAddress.isNull() &&
                    m_Computer->activeAddress == m_Computer->tailscaleAddress &&
                    !m_Computer->localAddress.isNull() &&
                    m_Computer->localAddress != m_Computer->tailscaleAddress) {
                bool lanChanged = false;
                if (tryPollComputer(&nam, m_Computer->localAddress, lanChanged)) {
                    stateChanged |= lanChanged;
                    qInfo() << m_Computer->name << "moved from Tailscale back to LAN at"
                            << m_Computer->activeAddress.toString();
                }
            }

            // Check if we failed after all retry attempts
            if (!online) {
                QWriteLocker lock(&m_Computer->lock);
                if (m_Computer->state != NvComputer::CS_OFFLINE) {
                    qInfo() << m_Computer->name << "is now offline";
                    m_Computer->state = NvComputer::CS_OFFLINE;
                    stateChanged = true;
                }
            }

            // Grab the applist if it's empty or it's been long enough that we need to refresh
            pollsSinceLastAppListFetch++;
            bool shouldUpdateAppList;
            {
                QReadLocker lock(&m_Computer->lock);
                shouldUpdateAppList = m_Computer->state == NvComputer::CS_ONLINE &&
                        m_Computer->pairState == NvComputer::PS_PAIRED &&
                        (m_Computer->appList.isEmpty() || pollsSinceLastAppListFetch >= POLLS_PER_APPLIST_FETCH);
            }
            if (shouldUpdateAppList) {
                // Notify prior to the app list poll since it may take a while, and we don't
                // want to delay onlining of a machine, especially if we already have a cached list.
                if (stateChanged) {
                    emit computerStateChanged(m_Computer);
                    stateChanged = false;
                }

                if (updateAppList(&nam, stateChanged)) {
                    pollsSinceLastAppListFetch = 0;
                }
            }

            if (stateChanged) {
                // Tell anyone listening that we've changed state
                emit computerStateChanged(m_Computer);
            }

            // Wait a bit to poll again, but do it in 100 ms chunks
            // so we can be interrupted reasonably quickly.
            // FIXME: QWaitCondition would be better.
            for (int i = 0; i < 30 && !isInterruptionRequested(); i++) {
                QThread::msleep(100);
            }
        }
    }

signals:
   void computerStateChanged(QSharedPointer<NvComputer> computer);

private:
    ComputerManager* m_ComputerManager;
    QSharedPointer<NvComputer> m_Computer;
};

ComputerManager::ComputerManager(StreamingPreferences* prefs)
    : m_Prefs(prefs),
      m_PollingRef(0),
      m_MdnsBrowser(nullptr),
      m_CompatFetcher(nullptr),
      m_NeedsDelayedFlush(false),
      m_NextPairingAttemptId(0)
{
    QSettings settings;

    // If there's a hosts backup copy, we must have failed to commit
    // a previous update before exiting. Restore the backup now.
    int hosts = settings.beginReadArray(SER_HOSTS_BACKUP);
    if (hosts == 0) {
        // If there's no host backup, read from the primary location.
        settings.endArray();
        hosts = settings.beginReadArray(SER_HOSTS);
    }

    // Inflate our hosts from QSettings
    bool anyHostMigrated = false;
    for (int i = 0; i < hosts; i++) {
        settings.setArrayIndex(i);
        QSharedPointer<NvComputer> computer = QSharedPointer<NvComputer>::create(settings);
        m_KnownHosts[computer->storageKey()] = computer;
        // NB: the saved-state snapshot (m_LastSerializedHosts, below) is taken AFTER the
        // constructor's address migration, so a migrated host compares equal to it and
        // saveHost() will never write the repair out. That is why this flag exists — see
        // NvComputer::migratedOnLoad.
        anyHostMigrated |= computer->migratedOnLoad;
    }
    settings.endArray();

    // Collect already-claimed server IDs before migrating any legacy hosts offline,
    // since legacy UUIDs can sort before already-migrated entries.
    QSet<QString> claimedServerIds;
    for (const QSharedPointer<NvComputer>& computer : std::as_const(m_KnownHosts)) {
        if (!computer->serverId.isEmpty()) {
            claimedServerIds.insert(computer->serverId);
        }
    }

    bool migratedAnyOffline = false;
    for (const QSharedPointer<NvComputer>& computer : std::as_const(m_KnownHosts)) {
        if (computer->serverId.isEmpty() && !computer->serverCert.isNull()) {
            // Eagerly migrate single self-signed pinned certificates offline.
            // CA-issued certificates and unpaired hosts will be migrated lazily when next online.
            QByteArray certPem = computer->serverCert.toPem();
            PSERVER_IDENTITY rawId = nullptr;
            int idStatus = LiComputeServerIdentityFromCert(certPem.constData(), nullptr, 0, &rawId);
            QScopedPointer<SERVER_IDENTITY, ServerIdentityDeleter> id(rawId);
            if (idStatus == LI_SID_OK && id && id->serverId != nullptr) {
                QString computedId = QString::fromUtf8(id->serverId);
                if (!claimedServerIds.contains(computedId)) {
                    computer->serverId = computedId;
                    claimedServerIds.insert(computedId);
                    migratedAnyOffline = true;
                    qInfo() << "Migrated host" << computer->name << "offline to server ID" << computedId;
                }
                else {
                    qWarning() << "Skipping duplicate offline migration for" << computer->name
                               << "with server ID" << computedId;
                }
            }
        }

        m_LastSerializedHosts[computer->storageKey()] = *computer;
    }

    // Phase Desk: no compatibility list is fetched from the internet. It only listed old
    // GeForce Experience versions, which Moonlight-compatible host applications are not.

    // Start the delayed flush thread to handle saveHosts() calls
    m_DelayedFlushThread = new DelayedFlushThread(this);
    m_DelayedFlushThread->start();

    // Migration: older builds stored the host's Tailscale endpoint as a separate
    // cloned tile ("<uuid>#tailscale", aliasSuffix "tailscale"). Fold each clone's
    // address into its parent's tailscaleAddress and drop the clone so a single
    // unified tile remains. Runs before any worker thread touches the map, so no
    // locking is required.
    {
        QList<QString> cloneKeys;
        for (auto it = m_KnownHosts.constBegin(); it != m_KnownHosts.constEnd(); ++it) {
            if (it.value()->aliasSuffix == QStringLiteral("tailscale")) {
                cloneKeys.append(it.key());
            }
        }
        for (const auto& cloneKey : cloneKeys) {
            QSharedPointer<NvComputer> clone = m_KnownHosts.value(cloneKey);
            QSharedPointer<NvComputer> parent = m_KnownHosts.value(clone->uuid);  // bare uuid = parent
            if (parent != nullptr && parent != clone) {
                NvAddress ts = !clone->manualAddress.isNull() ? clone->manualAddress
                                                              : clone->activeAddress;
                if (!ts.isNull()) {
                    parent->tailscaleAddress = ts;
                }
            }
            m_KnownHosts.remove(cloneKey);
            m_LastSerializedHosts.remove(cloneKey);
        }
        if (!cloneKeys.isEmpty()) {
            saveHosts();
        }
    }

    // Migration: write out any address repair the NvComputer constructors performed. This
    // has to be an unconditional saveHosts() and not saveHost(), because saveHost() decides
    // by comparing against m_LastSerializedHosts — which was seeded from the already-repaired
    // copies a few lines above and therefore always matches. Same shape as the clone
    // migration directly above, and placed here for the same reason: after the flush thread
    // is running, so the request is not dropped.
    if (anyHostMigrated || migratedAnyOffline) {
        saveHosts();
    }

    // To quit in a timely manner, we must block additional requests
    // after we receive the aboutToQuit() signal. This is necessary
    // because NvHTTP uses aboutToQuit() to abort requests in progress
    // while quitting, however this is a one time signal - additional
    // requests would not be aborted and block termination.
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &ComputerManager::handleAboutToQuit);
}

ComputerManager::~ComputerManager()
{
    // Stop the delayed flush thread before acquiring the lock in write mode
    // to avoid deadlocking with a flush that needs the lock in read mode.
    {
        // Acquire the delayed flush mutex before requesting interruption and
        // waking the thread so we cannot race with its predicate check and wait().
        {
            QMutexLocker locker(&m_DelayedFlushMutex);
            m_DelayedFlushThread->requestInterruption();
            m_DelayedFlushCondition.wakeOne();
        }

        // Wait for it to terminate (and finish any pending flush)
        m_DelayedFlushThread->wait();
        delete m_DelayedFlushThread;

        // Delayed flushes should have completed by now
        Q_ASSERT(!m_NeedsDelayedFlush);
    }

    QMap<QString, ComputerPollingEntry*> pollEntries;
    {
        QWriteLocker lock(&m_Lock);

        // Prevent any new polling threads from starting during teardown
        m_PollingRef = 0;

        // Delete machines that haven't been resolved yet
        while (!m_PendingResolution.isEmpty()) {
            MdnsPendingComputer* computer = m_PendingResolution.first();
            delete computer;
            m_PendingResolution.removeFirst();
        }

        // Delete the browser to stop discovery
        delete m_MdnsBrowser;
        m_MdnsBrowser = nullptr;

        // Detach and interrupt polling entries under m_Lock, then release m_Lock
        // before deleting them (which calls QThread::wait()) so polling threads
        // that acquire m_Lock cannot deadlock with teardown.
        pollEntries.swap(m_PollEntries);
        for (ComputerPollingEntry* entry : std::as_const(pollEntries)) {
            entry->interrupt();
        }

        // Release our references to NvComputer objects now so any in-flight
        // migration bails out promptly once m_Lock is released.
        m_KnownHosts.clear();
    }

    // Delete all polling entries (and wait for associated threads to exit) outside m_Lock
    for (ComputerPollingEntry* entry : std::as_const(pollEntries)) {
        delete entry;
    }
}

void DelayedFlushThread::run() {
    for (;;) {
        // Wait for a delayed flush request or an interruption
        {
            QMutexLocker locker(&m_ComputerManager->m_DelayedFlushMutex);

            while (!QThread::currentThread()->isInterruptionRequested() && !m_ComputerManager->m_NeedsDelayedFlush) {
                m_ComputerManager->m_DelayedFlushCondition.wait(&m_ComputerManager->m_DelayedFlushMutex);
            }

            // Bail without flushing if we woke up for an interruption alone.
            // If we have both an interruption and a flush request, do the flush.
            if (!m_ComputerManager->m_NeedsDelayedFlush) {
                Q_ASSERT(QThread::currentThread()->isInterruptionRequested());
                break;
            }

            // Reset the delayed flush flag to ensure any racing saveHosts() call will set it again
            m_ComputerManager->m_NeedsDelayedFlush = false;

            // Update the last serialized hosts map under the delayed flush mutex
            m_ComputerManager->m_LastSerializedHosts.clear();
            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                for (const QSharedPointer<NvComputer>& computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                    // Copy the current state of the NvComputer to allow us to check later if we need
                    // to serialize it again when attribute updates occur.
                    // storageKey() takes the computer's own lock, so it is read first.
                    const QString key = computer->storageKey();
                    QReadLocker computerLock(&computer->lock);
                    m_ComputerManager->m_LastSerializedHosts[key] = *computer;
                }
            }
        }

        // Perform the flush
        {
            QSettings settings;

            // First, write to the backup location
            settings.beginWriteArray(SER_HOSTS_BACKUP);
            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                int i = 0;
                for (const QSharedPointer<NvComputer>& computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                    settings.setArrayIndex(i++);
                    computer->serialize(settings, false);
                }
            }
            settings.endArray();

            // Next, write to the primary location
            settings.remove(SER_HOSTS);
            settings.beginWriteArray(SER_HOSTS);
            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                int i = 0;
                for (const QSharedPointer<NvComputer>& computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                    settings.setArrayIndex(i++);
                    computer->serialize(settings, true);
                }
            }
            settings.endArray();

            // Finally, delete the backup copy
            settings.remove(SER_HOSTS_BACKUP);
        }
    }
}

void ComputerManager::saveHosts()
{
    Q_ASSERT(m_DelayedFlushThread != nullptr && m_DelayedFlushThread->isRunning());

    // Punt to a worker thread because QSettings on macOS can take ages (> 500 ms)
    // to persist our host list to disk (especially when a host has a bunch of apps).
    QMutexLocker locker(&m_DelayedFlushMutex);
    m_NeedsDelayedFlush = true;
    m_DelayedFlushCondition.wakeOne();
}

QHostAddress ComputerManager::getBestGlobalAddressV6(QVector<QHostAddress> &addresses)
{
    for (const QHostAddress& address : addresses) {
        if (address.protocol() == QAbstractSocket::IPv6Protocol) {
            if (address.isInSubnet(QHostAddress("fe80::"), 10)) {
                // Link-local
                continue;
            }

            if (address.isInSubnet(QHostAddress("fec0::"), 10)) {
                qInfo() << "Ignoring site-local address:" << address;
                continue;
            }

            if (address.isInSubnet(QHostAddress("fc00::"), 7)) {
                qInfo() << "Ignoring ULA:" << address;
                continue;
            }

            if (address.isInSubnet(QHostAddress("2002::"), 16)) {
                qInfo() << "Ignoring 6to4 address:" << address;
                continue;
            }

            if (address.isInSubnet(QHostAddress("2001::"), 32)) {
                qInfo() << "Ignoring Teredo address:" << address;
                continue;
            }

            return address;
        }
    }

    return QHostAddress();
}

void ComputerManager::startPolling()
{
    QWriteLocker lock(&m_Lock);

    if (++m_PollingRef > 1) {
        // Someone polls one computer only: everyone now gets the full search.
        widenPollingLocked();
        return;
    }

    startMdnsLocked();

    // Start polling threads for each known host
    QMapIterator<QString, QSharedPointer<NvComputer>> i(m_KnownHosts);
    while (i.hasNext()) {
        i.next();
        startPollingComputer(i.value());
    }
}

// Must hold m_Lock for write
void ComputerManager::startMdnsLocked()
{
    if (m_Prefs->enableMdns) {
        // Start an MDNS query for GameStream hosts
        m_MdnsServer.reset(new QMdnsEngine::Server());
        m_MdnsBrowser = new QMdnsEngine::Browser(m_MdnsServer.data(), "_nvstream._tcp.local.");
        connect(m_MdnsBrowser, &QMdnsEngine::Browser::serviceAdded,
                this, [this](const QMdnsEngine::Service& service) {
            qInfo() << "Discovered mDNS host:" << service.hostname();

            MdnsPendingComputer* pendingComputer = new MdnsPendingComputer(m_MdnsServer, service);
            connect(pendingComputer, &MdnsPendingComputer::resolvedHost,
                    this, &ComputerManager::handleMdnsServiceResolved);
            m_PendingResolution.append(pendingComputer);
        });
    }
    else {
        qWarning() << "mDNS is disabled by user preference";
    }
}

void ComputerManager::startPollingOnly(const QString& uuid)
{
    QWriteLocker lock(&m_Lock);

    // Already polling (everything, or this one): nothing to narrow.
    if (++m_PollingRef > 1) {
        return;
    }
    m_PollOnlyUuid = uuid;
    for (const QSharedPointer<NvComputer>& computer : std::as_const(m_KnownHosts)) {
        startPollingComputer(computer);
    }
}

void ComputerManager::widenPolling()
{
    QWriteLocker lock(&m_Lock);
    widenPollingLocked();
}

// Must hold m_Lock for write
void ComputerManager::widenPollingLocked()
{
    if (m_PollingRef == 0 || m_PollOnlyUuid.isEmpty()) {
        return;
    }
    m_PollOnlyUuid.clear();
    startMdnsLocked();
    for (const QSharedPointer<NvComputer>& computer : std::as_const(m_KnownHosts)) {
        startPollingComputer(computer);
    }
}

// Must hold m_Lock for write
void ComputerManager::startPollingComputer(QSharedPointer<NvComputer> computer)
{
    if (m_PollingRef == 0) {
        return;
    }
    if (!m_PollOnlyUuid.isEmpty()) {
        QReadLocker cLock(&computer->lock);
        if (computer->uuid != m_PollOnlyUuid) {
            return;
        }
    }

    ComputerPollingEntry* pollingEntry;

    const QString pollKey = computer->storageKey();
    if (!m_PollEntries.contains(pollKey)) {
        pollingEntry = m_PollEntries[pollKey] = new ComputerPollingEntry();
    }
    else {
        pollingEntry = m_PollEntries[pollKey];
    }

    if (!pollingEntry->isActive()) {
        PcMonitorThread* thread = new PcMonitorThread(this, computer);
        connect(thread, &PcMonitorThread::computerStateChanged,
                this, &ComputerManager::handleComputerStateChanged);
        pollingEntry->setActiveThread(thread);
        thread->start();
    }
}

// Must hold m_Lock for read or write
QSharedPointer<NvComputer> ComputerManager::findHostByServerIdLocked(const QString& serverId) const
{
    if (serverId.isEmpty()) {
        return QSharedPointer<NvComputer>();
    }

    for (const QSharedPointer<NvComputer>& computer : std::as_const(m_KnownHosts)) {
        QReadLocker computerLock(&computer->lock);
        if (computer->serverId == serverId) {
            return computer;
        }
    }

    return QSharedPointer<NvComputer>();
}

// Must hold m_Lock for read or write
QSharedPointer<NvComputer> ComputerManager::findMatchingLegacyHostLocked(const QString& legacyUuid,
                                                                         const NvAddress& address,
                                                                         uint16_t httpsPort,
                                                                         const QString& verifiedServerId) const
{
    if (legacyUuid.isEmpty()) {
        return QSharedPointer<NvComputer>();
    }

    QSharedPointer<NvComputer> candidate = m_KnownHosts.value(legacyUuid);
    if (!candidate) {
        return QSharedPointer<NvComputer>();
    }

    QReadLocker computerLock(&candidate->lock);
    if (!candidate->serverId.isEmpty()) {
        return QSharedPointer<NvComputer>();
    }
    if (!legacyPairedCertMatchesIdentity(candidate->serverCert, address, httpsPort, verifiedServerId)) {
        return QSharedPointer<NvComputer>();
    }

    return candidate;
}

void ComputerManager::handleMdnsServiceResolved(MdnsPendingComputer* computer,
                                                QVector<QHostAddress>& addresses)
{
    // ⚠️ An mDNS answer can come from the resolver's cache as well as from the host, and
    // following it up means a serverinfo request — a TCP connection — to that address. For a
    // host this client put to sleep that would be the very packet that wakes it, so answers
    // pointing at a held host are dropped here. The host comes back through Wake.
    {
        QReadLocker lock(&m_Lock);
        for (const QSharedPointer<NvComputer>& known : std::as_const(m_KnownHosts)) {
            bool held;
            {
                QReadLocker cLock(&known->lock);
                held = known->heldAsleep;
            }
            // uniqueAddresses() takes the lock itself: not while we hold it.
            if (!held) {
                continue;
            }
            for (const NvAddress& a : known->uniqueAddresses()) {
                for (const QHostAddress& resolved : std::as_const(addresses)) {
                    if (a.address() == resolved.toString()) {
                        m_PendingResolution.removeOne(computer);
                        computer->deleteLater();
                        return;
                    }
                }
            }
        }
    }

    {
        QMutexLocker l(&m_PdMdnsLock);
        QStringList& known = m_PdMdnsAddrs[QString(computer->hostname()).toLower()];
        for (const QHostAddress& a : std::as_const(addresses)) {
            if (a.protocol() != QAbstractSocket::IPv4Protocol || a.isLoopback()) continue;
            const QString s = a.toString() + ":" + QString::number(computer->port());
            if (!known.contains(s)) known.append(s);
        }
        qInfo() << "[mdns]" << computer->hostname() << "announced" << known;
    }

    QHostAddress v6Global = getBestGlobalAddressV6(addresses);
    bool added = false;

    // Add the host using the IPv4 address.
    //
    // ⚠️ Not simply the first IPv4 in the list. A host running Tailscale announces its 100.x
    // interface address alongside the LAN one, in no guaranteed order, and taking whichever
    // came first could file the Tailscale address as the host's LAN address — which then
    // answers from everywhere and pins the poller to the slow path (the §34 bug, reached
    // through mDNS instead of serverinfo). Prefer a real LAN address; a Tailscale-range one
    // is used only when it is all the host offered, and PendingAddTask then routes it into
    // the Tailscale slot rather than the LAN one.
    QHostAddress chosenV4;
    // Phase Desk: an address on this computer's local network wins over every other one the
    // host announced (ZeroTier, Tailscale, a VPN adapter). A host on ZeroTier announces its
    // ZeroTier address over mDNS too, and taking it would file the host on ZeroTier.
    for (const QHostAddress& address : std::as_const(addresses)) {
        if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback() &&
                PdNetwork::classify(address) == PdNetwork::Local) {
            chosenV4 = address;
            break;
        }
    }
    for (const QHostAddress& address : std::as_const(addresses)) {
        if (!chosenV4.isNull() && PdNetwork::classify(chosenV4) == PdNetwork::Local) {
            break;
        }
        if (address.protocol() != QAbstractSocket::IPv4Protocol || address.isLoopback()) {
            continue;
        }
        if (NvAddress(address, computer->port()).isTailscaleRange()) {
            if (chosenV4.isNull()) {
                chosenV4 = address;
            }
            continue;
        }
        chosenV4 = address;
        break;
    }
    if (!chosenV4.isNull()) {
        // NB: We don't just call addNewHost() here with v6Global because the IPv6
        // address may not be reachable (if the user hasn't installed the IPv6 helper yet
        // or if this host lacks outbound IPv6 capability). We want to add IPv6 even if
        // it's not currently reachable.
        addNewHost(NvAddress(chosenV4, computer->port()),
                   true, computer->hostname(),
                   NvAddress(v6Global, computer->port()));
        added = true;
    }

    if (!added) {
        // If we get here, there wasn't an IPv4 address so we'll do it v6-only
        for (const QHostAddress& address : std::as_const(addresses)) {
            if (address.protocol() == QAbstractSocket::IPv6Protocol) {
                // Use a link-local or site-local address for the "local address"
                if (address.isInSubnet(QHostAddress("fe80::"), 10) ||
                        address.isInSubnet(QHostAddress("fec0::"), 10) ||
                        address.isInSubnet(QHostAddress("fc00::"), 7)) {
                    addNewHost(NvAddress(address, computer->port()),
                               true, computer->hostname(),
                               NvAddress(v6Global, computer->port()));
                    break;
                }
            }
        }
    }

    m_PendingResolution.removeOne(computer);
    computer->deleteLater();
}

void ComputerManager::saveHost(QSharedPointer<NvComputer> computer)
{
    // Keyed by storageKey(), which is what populates the map — `uuid` alone misses for any
    // host carrying an aliasSuffix, and a miss returns a default-constructed NvComputer that
    // never compares equal, so every state change queued a pointless flush.
    //
    // Taken BEFORE the read lock below on purpose: storageKey() acquires that same lock, and
    // nesting it under a held one risks stalling behind a queued writer.
    const QString key = computer->storageKey();

    // If no serializable properties changed, don't bother saving hosts
    QMutexLocker lock(&m_DelayedFlushMutex);
    QReadLocker computerLock(&computer->lock);
    if (!m_LastSerializedHosts.value(key).isEqualSerialized(*computer)) {
        // Queue a request for a delayed flush to QSettings outside of the lock
        computerLock.unlock();
        lock.unlock();
        saveHosts();
    }
}

void ComputerManager::handleComputerStateChanged(QSharedPointer<NvComputer> computer)
{
    // Ignore stale queued signals for hosts that have already been deleted
    {
        QReadLocker lock(&m_Lock);
        if (m_KnownHosts.value(computer->uuid) != computer) {
            return;
        }
    }

    emit computerStateChanged(computer);

    // Save updates to this host
    saveHost(computer);

    // Phase Desk: the other hosts a paired host sees at home
    pdConsiderListedHosts(computer);
}

void ComputerManager::handleQuitAppCompleted(QSharedPointer<NvComputer> computer, QString error)
{
    if (error.isEmpty()) {
        handleComputerStateChanged(computer);
    }

    emit quitAppCompleted(error.isEmpty() ? QVariant() : error);
}

void ComputerManager::handlePairingCompleted(QSharedPointer<NvComputer> computer, QString error, quint64 attemptId)
{
    // Ignore stale queued signals for hosts that have already been deleted
    {
        QReadLocker lock(&m_Lock);
        if (m_KnownHosts.value(computer->uuid) != computer) {
            return;
        }
    }

    if (error.isEmpty()) {
        // Persist the newly pinned server certificate for this host
        saveHost(computer);
    }

    // Ignore completions from superseded pairing attempts for this host
    if (m_ActivePairingAttempts.value(computer->uuid) != attemptId) {
        return;
    }
    m_ActivePairingAttempts.remove(computer->uuid);

    emit pairingCompleted(computer, error);
}

QVector<QSharedPointer<NvComputer>> ComputerManager::getComputers()
{
    QList<QSharedPointer<NvComputer>> all;
    {
        QReadLocker lock(&m_Lock);
        all = m_KnownHosts.values();
    }

    // Return a sorted host list. Phase Desk: never the computer it runs on, wherever that
    // host came from (an older saved list, an address that later turned out to be ours).
    // Checked after m_Lock is released, so the two locks are never held in this order.
    QVector<QSharedPointer<NvComputer>> hosts;
    for (const QSharedPointer<NvComputer>& c : std::as_const(all)) {
        QReadLocker cLock(&c->lock);
        if (!c->isThisComputer()) hosts.append(c);
    }
    std::stable_sort(hosts.begin(), hosts.end(), [](const QSharedPointer<NvComputer>& host1, const QSharedPointer<NvComputer>& host2) {
        return host1->name.toLower() < host2->name.toLower();
    });
    return hosts;
}

class DeferredHostDeletionTask : public QRunnable
{
public:
    DeferredHostDeletionTask(ComputerPollingEntry* pollingEntry)
        : m_PollingEntry(pollingEntry) {}

    void run()
    {
        // Wait for all polling threads to stop and clean up the polling entry.
        delete m_PollingEntry;
    }

private:
    ComputerPollingEntry* m_PollingEntry;
};

void ComputerManager::deleteHost(QSharedPointer<NvComputer> computer)
{
    ComputerPollingEntry* pollingEntry;
    QString orphanedUuid;

    // Hosts are stored under their storage key. Read before m_Lock is taken: storageKey()
    // takes the computer's own lock.
    const QString delKey = computer->storageKey();

    // Remove the host from our maps synchronously so models and background
    // lookups can no longer observe it while deferred cleanup is running.
    {
        QWriteLocker lock(&m_Lock);
        if (m_KnownHosts.value(delKey) != computer) {
            return;
        }

        pollingEntry = m_PollEntries.take(delKey);
        m_KnownHosts.remove(delKey);
        computer->markDeleted();

        // Streaming profiles and per-game overrides are keyed by UUID, while hosts are
        // keyed by storage key — so a legacy alias clone shares its uuid with the entry
        // it was cloned from. Disown those records only once nothing refers to the uuid
        // any more, or deleting one of a pair would take the survivor's settings with it.
        bool stillReferenced = false;
        for (const QSharedPointer<NvComputer>& other : std::as_const(m_KnownHosts)) {
            if (other->uuid == computer->uuid) {
                stillReferenced = true;
                break;
            }
        }
        if (!stillReferenced) {
            orphanedUuid = computer->uuid;
        }
    }

    // Interrupt polling synchronously so the polling thread stops immediately
    // even if deferred deletion is delayed or aboutToQuit() fires first.
    if (pollingEntry != nullptr) {
        pollingEntry->interrupt();
    }

    m_ActivePairingAttempts.remove(computer->uuid);

    // Delete cached box art synchronously so a rapid re-add of the same host
    // cannot race with deferred cache removal.
    BoxArtManager::deleteBoxArt(computer);

    // Persist the new host list with this computer deleted
    saveHosts();

    // …and the settings that hung off this host. Box art was already cleaned up here;
    // profiles and per-game overrides were not, so every host ever deleted left its
    // settings behind permanently — unreachable, because the only key that could find
    // them again was the uuid that just went away.
    if (!orphanedUuid.isEmpty()) {
        HostProfileManager::get()->forgetHost(orphanedUuid);
        AppSettingsManager::get()->forgetHost(orphanedUuid);
        // Play time is keyed by uuid like the two above, so deleting a host takes its
        // hours with it. The guard that matters is the same one: orphanedUuid is only
        // set once nothing refers to the uuid any more.
        PlaytimeManager::get()->forgetHost(orphanedUuid);
        // And the codecs its streams found (backend/codectest.h), keyed the same way.
        CodecTest::forgetHost(orphanedUuid);
    }

    // Punt to a worker thread to avoid stalling the
    // UI while waiting for the polling thread to die
    if (pollingEntry != nullptr) {
        QThreadPool::globalInstance()->start(new DeferredHostDeletionTask(pollingEntry));
    }
}

void ComputerManager::renameHost(QSharedPointer<NvComputer> computer, QString name)
{
    {
        QWriteLocker lock(&computer->lock);

        computer->name = name;
        computer->hasCustomName = true;
    }

    // Notify the UI of the state change
    handleComputerStateChanged(computer);
}

void ComputerManager::clientSideAttributeUpdated(QSharedPointer<NvComputer> computer)
{
    // Notify the UI of the state change
    handleComputerStateChanged(computer);
}

void ComputerManager::handleAboutToQuit()
{
    QReadLocker lock(&m_Lock);

    // Interrupt polling threads immediately, so they
    // avoid making additional requests while quitting
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        entry->interrupt();
    }
}

class PendingPairingTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    PendingPairingTask(ComputerManager* computerManager, QSharedPointer<NvComputer> computer, QString pin, quint64 attemptId)
        : m_Computer(computer),
          m_Pin(pin),
          m_AttemptId(attemptId)
    {
        connect(this, &PendingPairingTask::pairingCompleted,
                computerManager, &ComputerManager::handlePairingCompleted);
    }

signals:
    void pairingCompleted(QSharedPointer<NvComputer> computer, QString error, quint64 attemptId);

private:
    void run()
    {
        NvPairingManager pairingManager(m_Computer.data());

        QString appVersion;
        {
            QReadLocker lock(&m_Computer->lock);
            appVersion = m_Computer->appVersion;
        }

        try {
           QSslCertificate serverCert;
           NvPairingManager::PairState result = pairingManager.pair(appVersion, m_Pin, serverCert);
           switch (result)
           {
           case NvPairingManager::PairState::PIN_WRONG:
               emit pairingCompleted(m_Computer, tr("The PIN from the PC didn't match. Please try again."), m_AttemptId);
               break;
           case NvPairingManager::PairState::FAILED:
           {
               int currentGameId;
               {
                   QReadLocker lock(&m_Computer->lock);
                   currentGameId = m_Computer->currentGameId;
               }
               if (currentGameId != 0) {
                   emit pairingCompleted(m_Computer, tr("A session is still running on that computer. End it, or restart the computer, then try pairing again."), m_AttemptId);
               }
               else {
                   emit pairingCompleted(m_Computer, tr("Pairing failed. Please try again."), m_AttemptId);
               }
               break;
           }
           case NvPairingManager::PairState::ALREADY_IN_PROGRESS:
               emit pairingCompleted(m_Computer, tr("Another pairing attempt is already in progress."), m_AttemptId);
               break;
           case NvPairingManager::PairState::PAIRED:
           {
               {
                   QWriteLocker lock(&m_Computer->lock);
                   m_Computer->serverCert = m_Computer->isCaTrustedIdentity() ? QSslCertificate() : serverCert;
               }
               emit pairingCompleted(m_Computer, nullptr, m_AttemptId);
               break;
           }
           }
        } catch (const GfeHttpResponseException& e) {
            emit pairingCompleted(m_Computer, tr("The host returned an error: %1").arg(e.toQString()), m_AttemptId);
        } catch (const QtNetworkReplyException& e) {
            emit pairingCompleted(m_Computer, e.toQString(), m_AttemptId);
        }
    }

    QSharedPointer<NvComputer> m_Computer;
    QString m_Pin;
    quint64 m_AttemptId;
};

void ComputerManager::pairHost(QSharedPointer<NvComputer> computer, QString pin)
{
    bool self;
    {
        QReadLocker lock(&computer->lock);
        self = computer->isThisComputer();
    }
    if (self) {
        emit pairingCompleted(computer, tr("That's this computer. Phase Desk can't connect to itself."));
        return;
    }
    quint64 attemptId = ++m_NextPairingAttemptId;
    m_ActivePairingAttempts[computer->uuid] = attemptId;

    // Punt to a worker thread to avoid stalling the
    // UI while waiting for pairing to complete
    PendingPairingTask* pairing = new PendingPairingTask(this, computer, pin, attemptId);
    QThreadPool::globalInstance()->start(pairing);
}

class PendingQuitTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    PendingQuitTask(ComputerManager* computerManager, QSharedPointer<NvComputer> computer)
        : m_Computer(computer)
    {
        connect(this, &PendingQuitTask::quitAppCompleted,
                computerManager, &ComputerManager::handleQuitAppCompleted);
    }

signals:
    void quitAppCompleted(QSharedPointer<NvComputer> computer, QString error);

private:
    void run()
    {
        NvHTTP http(m_Computer.data());

        try {
            int currentGameId;
            {
                QReadLocker lock(&m_Computer->lock);
                currentGameId = m_Computer->currentGameId;
            }

            if (currentGameId != 0) {
                http.quitApp();

                QWriteLocker lock(&m_Computer->lock);
                m_Computer->currentGameId = 0;
            }

            emit quitAppCompleted(m_Computer, QString());
        } catch (const GfeHttpResponseException& e) {
            if (e.getStatusCode() == 599) {
                // 599 is quitApp() finding the game still running after the host accepted the
                // quit. Upstream's text blamed another device for starting it; on 16/10/2026 it
                // was this PC's own Xbox app game, which the host cannot close (see session.cpp,
                // the same case at the end of a stream), so the message says only what is known.
                emit quitAppCompleted(m_Computer, tr("The host couldn't end the session, and the app is still running. "
                                                     "Close it on the host."));
            }
            else {
                emit quitAppCompleted(m_Computer, e.toQString());
            }
        } catch (const QtNetworkReplyException& e) {
            emit quitAppCompleted(m_Computer, e.toQString());
        }
    }

    QSharedPointer<NvComputer> m_Computer;
};

void ComputerManager::quitRunningApp(QSharedPointer<NvComputer> computer)
{
    PendingQuitTask* quit = new PendingQuitTask(this, computer);
    QThreadPool::globalInstance()->start(quit);
}

void ComputerManager::stopPollingAsync()
{
    QWriteLocker lock(&m_Lock);

    Q_ASSERT(m_PollingRef > 0);
    if (--m_PollingRef > 0) {
        return;
    }
    m_PollOnlyUuid.clear();

    // Delete machines that haven't been resolved yet
    while (!m_PendingResolution.isEmpty()) {
        MdnsPendingComputer* computer = m_PendingResolution.first();
        computer->deleteLater();
        m_PendingResolution.removeFirst();
    }

    // Delete the browser and server to stop discovery and refresh polling
    delete m_MdnsBrowser;
    m_MdnsBrowser = nullptr;
    m_MdnsServer.reset();

    // Interrupt all threads, but don't wait for them to terminate
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        entry->interrupt();
    }
}

void ComputerManager::addNewHostManually(QString address)
{
    // Phase Desk never connects to the computer it runs on.
    if (PdNetwork::isOwnHost(address)) {
        emit thisComputerRefused();
        return;
    }

    QUrl url = QUrl::fromUserInput("moonlight://" + address);
    if (url.isValid() && !url.host().isEmpty() && url.scheme() == "moonlight") {
        // If there wasn't a port specified, use the default
        addNewHost(NvAddress(url.host(), url.port(DEFAULT_HTTP_PORT)), false);
    }
    else if (QHostAddress(address).protocol() == QAbstractSocket::IPv6Protocol) {
        // The user specified an IPv6 literal without URL escaping, so use the default port
        addNewHost(NvAddress(address, DEFAULT_HTTP_PORT), false);
    }
    else {
        emit computerAddCompleted(false, false);
    }
}

class PendingAddTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    PendingAddTask(ComputerManager* computerManager, QString name, NvAddress address, NvAddress mdnsIpv6Address, bool mdns)
        : m_ComputerManager(computerManager),
          m_Name(name),
          m_Address(address),
          m_MdnsIpv6Address(mdnsIpv6Address),
          m_Mdns(mdns),
          m_AboutToQuit(false)
    {
        connect(this, &PendingAddTask::computerAddCompleted,
                computerManager, &ComputerManager::computerAddCompleted);
        connect(this, &PendingAddTask::thisComputerRefused,
                computerManager, &ComputerManager::thisComputerRefused);
        connect(this, &PendingAddTask::computerStateChanged,
                computerManager, &ComputerManager::handleComputerStateChanged);
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
                this, &PendingAddTask::handleAboutToQuit);
    }

    // Phase Desk: this address comes from a paired host's list of the other hosts at home
    // (PdHosts). Quiet like an announced host; only the computer with the listed id is added.
    void setListed(const QString& expectedId, const QStringList& listedAddresses)
    {
        m_Listed = true;
        m_ExpectedId = expectedId;
        m_ListedAddresses = listedAddresses;
    }

signals:
    void computerAddCompleted(QVariant success, QVariant detectedPortBlocking);
    void thisComputerRefused();

    void computerStateChanged(QSharedPointer<NvComputer> computer);

private:
    void handleAboutToQuit()
    {
        m_AboutToQuit = true;
    }

    QString fetchServerInfo(NvHTTP& http)
    {
        QString serverInfo;

        // Do nothing if we're quitting
        if (m_AboutToQuit) {
            return QString();
        }

        try {
            // There's a race condition between GameStream servers reporting presence over
            // mDNS and the HTTPS server being ready to respond to our queries. To work
            // around this issue, we will issue the request again after a few seconds if
            // we see a ServiceUnavailableError error.
            try {
                serverInfo = http.getServerInfo(NvHTTP::NVLL_VERBOSE);
            } catch (const QtNetworkReplyException& e) {
                if (e.getError() == QNetworkReply::ServiceUnavailableError) {
                    qWarning() << "Retrying request in 5 seconds after ServiceUnavailableError";
                    QThread::sleep(5);
                    serverInfo = http.getServerInfo(NvHTTP::NVLL_VERBOSE);
                    qInfo() << "Retry successful";
                }
                else {
                    // Rethrow other errors
                    throw e;
                }
            }
            return serverInfo;
        } catch (...) {
            if (!m_Mdns) {
                unsigned int portTestResult;

                if (m_ComputerManager->m_Prefs->detectNetworkBlocking) {
                    // We failed to connect to the specified PC. Let's test to make sure this network
                    // isn't blocking Moonlight, so we can tell the user about it.
                    portTestResult = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443,
                                                              ML_PORT_FLAG_TCP_47984 | ML_PORT_FLAG_TCP_47989);
                }
                else {
                    portTestResult = 0;
                }

                emit computerAddCompleted(false, portTestResult != 0 && portTestResult != ML_TEST_RESULT_INCONCLUSIVE);
            }
            return QString();
        }
    }

    void run()
    {
        // Use the placeholder UID for the initial poll, then we'll switch to the real one if it's not GFE
        NvHTTP http(m_Address, 0, QSslCertificate(), false);

        if (m_Listed) {
            qInfo() << "Asking PC" << m_Name << "listed by a paired host, at" << m_Address.toString();
        }
        else if (m_Mdns) {
            if (m_MdnsIpv6Address.isNull()) {
                qInfo() << "Processing new PC" << m_Name << "from mDNS with local address" << m_Address.toString();
            }
            else {
                qInfo() << "Processing new PC" << m_Name << "from mDNS with local address" << m_Address.toString()
                        << "and IPv6 address" << m_MdnsIpv6Address.toString();
            }
        }
        else {
            qInfo() << "Processing new PC at" << m_Address.toString() << "from user";
        }

        // Perform initial serverinfo fetch over HTTP to discover HttpsPort and basic metadata
        QString serverInfo = fetchServerInfo(http);
        if (serverInfo.isEmpty() && !m_MdnsIpv6Address.isNull()) {
            // Retry using the global IPv6 address if the IPv4 or link-local IPv6 address fails
            http.setAddress(m_MdnsIpv6Address);
            serverInfo = fetchServerInfo(http);
        }
        if (serverInfo.isEmpty()) {
            return;
        }

        // Create initial newComputer using HTTP serverinfo. Its identity is filled in below,
        // once it has been verified.
        QSharedPointer<NvComputer> newComputer = QSharedPointer<NvComputer>::create(http, serverInfo);
        if (m_Listed) {
            // Only the computer the paired host named: whatever else answers there is not added.
            if (newComputer->legacyUniqueId.compare(m_ExpectedId, Qt::CaseInsensitive) != 0) {
                qInfo() << "Listed PC" << m_Name << "at" << m_Address.toString()
                        << "answered as another computer (" << newComputer->legacyUniqueId << "); not added";
                return;
            }
            // Its other listed addresses are remembered with it (its other networks).
            for (const QString& s : std::as_const(m_ListedAddresses)) {
                if (!newComputer->seenAddresses.contains(s)) newComputer->seenAddresses.append(s);
            }
        }
        else if (m_Mdns) {
            // Phase Desk: every address the host announced, so its local one is known even
            // when another network answered first.
            for (const QString& s : m_ComputerManager->pdMdnsAddresses(m_Name)) {
                if (!newComputer->seenAddresses.contains(s)) newComputer->seenAddresses.append(s);
            }
        }

        // Phase Desk: the host answering is this computer itself (found over mDNS, or typed
        // as a name that resolves here). It is never added. Checked before the identity is
        // fetched, so this computer is told apart from a host that could not be verified.
        if (newComputer->isThisComputer()) {
            qInfo() << "Not adding" << newComputer->name << ": it is this computer";
            if (!m_Mdns) emit thisComputerRefused();
            return;
        }

        // Fetch and verify the cryptographic server identity over TLS on HttpsPort
        uint16_t verifiedHttpsPort = http.httpsPort();
        Q_ASSERT(verifiedHttpsPort != 0);
        VerifiedServerIdentity verified = fetchVerifiedServerIdentity(http.address(),
                                                                      verifiedHttpsPort,
                                                                      IDENTITY_ADD_TIMEOUT_MS);
        if (!verified.valid) {
            qWarning() << "Failed to verify server identity for" << http.address().toString()
                       << "HTTPS port" << verifiedHttpsPort << "(status" << verified.status << ")";
            if (!m_Mdns) {
                unsigned int portTestResult = 0;
                if (verified.status == LI_SID_CONNECT_FAILED && m_ComputerManager->m_Prefs->detectNetworkBlocking) {
                    portTestResult = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443,
                                                              ML_PORT_FLAG_TCP_47984 | ML_PORT_FLAG_TCP_47989);
                }
                emit computerAddCompleted(false, portTestResult != 0 && portTestResult != ML_TEST_RESULT_INCONCLUSIVE);
            }
            return;
        }

        // The verified identity is what this host is known by
        newComputer->uuid = verified.serverId;
        newComputer->serverId = verified.serverId;
        http.setTrueUid(!newComputer->isNvidiaServerSoftware);

        bool isCaTrusted = NvComputer::isCaTrustedServerId(verified.serverId);

        // Check if we already know this host (or an unmigrated legacy entry for it)
        bool needsHttpsServerInfo = isCaTrusted;
        QSslCertificate checkedServerCert;
        {
            QReadLocker lock(&m_ComputerManager->m_Lock);
            QSharedPointer<NvComputer> existingComputer = m_ComputerManager->findHostByServerIdLocked(verified.serverId);
            if (!existingComputer) {
                existingComputer = m_ComputerManager->findMatchingLegacyHostLocked(newComputer->legacyUniqueId,
                                                                                   http.address(),
                                                                                   verifiedHttpsPort,
                                                                                   verified.serverId);
            }

            if (existingComputer) {
                if (isCaTrusted) {
                    http.setPreferHttps(true);
                    http.setServerCert(QSslCertificate());
                    needsHttpsServerInfo = true;
                }
                else {
                    QReadLocker computerLock(&existingComputer->lock);
                    if (!existingComputer->serverCert.isNull()) {
                        checkedServerCert = existingComputer->serverCert;
                        http.setPreferHttps(false);
                        http.setServerCert(checkedServerCert);
                        needsHttpsServerInfo = true;
                    }
                }
            }
            else if (isCaTrusted) {
                http.setPreferHttps(true);
                http.setServerCert(QSslCertificate());
            }
        }

        // Fetch serverinfo again over HTTPS to verify pairing state (and confirm GameStream HTTPS endpoint for CA hosts)
        if (needsHttpsServerInfo) {
            Q_ASSERT(http.httpsPort() != 0);
            serverInfo = fetchServerInfo(http);
            if (serverInfo.isEmpty()) {
                return;
            }

            NvComputer httpsComputer(http, serverInfo);
            if (httpsComputer.legacyUniqueId != newComputer->legacyUniqueId) {
                qWarning() << "HTTPS serverinfo uniqueid mismatch:" << httpsComputer.legacyUniqueId << "!=" << newComputer->legacyUniqueId;
                if (!m_Mdns) {
                    emit computerAddCompleted(false, false);
                }
                return;
            }
            if (isCaTrusted && httpsComputer.activeHttpsPort != verifiedHttpsPort) {
                qWarning() << "HTTPS serverinfo reported unexpected HttpsPort" << httpsComputer.activeHttpsPort
                           << "for CA-trusted host" << http.address().toString()
                           << "(expected" << verifiedHttpsPort << ")";
                if (!m_Mdns) {
                    emit computerAddCompleted(false, false);
                }
                return;
            }
            httpsComputer.uuid = verified.serverId;
            httpsComputer.serverId = verified.serverId;
            newComputer->update(httpsComputer);
        }

        // Update addresses depending on the context
        if (m_Listed) {
            // A listed host can answer on the home network or on a VPN: only an address on one of
            // this computer's own local networks becomes the local address, a Tailscale-range one
            // goes to the Tailscale slot, and every other one stays among the remembered addresses.
            if (http.address() == m_Address) {
                if (m_Address.isTailscaleRange()) {
                    if (newComputer->tailscaleAddress.isNull()) {
                        newComputer->tailscaleAddress = m_Address;
                    }
                }
                else if (!m_Address.isLoopback() && PdNetwork::classify(m_Address.address()) == PdNetwork::Local) {
                    newComputer->localAddress = m_Address;
                }
            }
        }
        else if (m_Mdns) {
            // Only update local address if we actually reached the PC via this address.
            // If we reached it via the IPv6 address after the local address failed,
            // don't store the non-working local address.
            //
            // Phase Desk: the same classification the serverinfo constructor applies to LocalIP
            // (nvcomputer.cpp): a Tailscale-range address goes to the Tailscale slot, never
            // the LAN one, and loopback identifies no host at all. Without it an mDNS answer
            // from the 100.x interface became localAddress while also being tailscaleAddress,
            // and the LAN-preferred recovery in PcMonitorThread "moved back to LAN" onto the
            // very same address on every poll.
            if (http.address() == m_Address) {
                if (m_Address.isTailscaleRange()) {
                    if (newComputer->tailscaleAddress.isNull()) {
                        newComputer->tailscaleAddress = m_Address;
                    }
                }
                else if (!m_Address.isLoopback()) {
                    newComputer->localAddress = m_Address;
                }
            }

            // Phase Desk: no STUN lookup of the internet address. It is never used, and the
            // lookup contacted a server on the internet every time a computer was found.

            if (!m_MdnsIpv6Address.isNull()) {
                Q_ASSERT(QHostAddress(m_MdnsIpv6Address.address()).protocol() == QAbstractSocket::IPv6Protocol);
                newComputer->ipv6Address = m_MdnsIpv6Address;
            }
        }
        else {
            newComputer->manualAddress = m_Address;
        }

        while (true) {
            QSslCertificate certToVerify;

            // Check if this PC already exists using opportunistic read lock.
            // Only an already-migrated match (found by serverId) can be updated under
            // a read lock; both inserting a new host and migrating an unmigrated legacy
            // host require the write lock on m_Lock to serialize serverId ownership.
            m_ComputerManager->m_Lock.lockForRead();
            QSharedPointer<NvComputer> existingComputer = m_ComputerManager->findHostByServerIdLocked(verified.serverId);

            // If it doesn't already exist under verified.serverId, convert to a write lock
            // in preparation for either migrating a legacy entry or inserting a new host.
            //
            // NB: ComputerManager's lock protects the host map and serverId ownership transitions.
            // Individual host fields are protected by their own locks.
            if (!existingComputer) {
                m_ComputerManager->m_Lock.unlock();
                m_ComputerManager->m_Lock.lockForWrite();

                // Since we had to unlock to lock for write, someone could have raced and added
                // or migrated this PC before us. Check by serverId first, then legacy match.
                existingComputer = m_ComputerManager->findHostByServerIdLocked(verified.serverId);
                if (!existingComputer) {
                    existingComputer = m_ComputerManager->findMatchingLegacyHostLocked(newComputer->legacyUniqueId,
                                                                                       http.address(),
                                                                                       verifiedHttpsPort,
                                                                                       verified.serverId);
                }
            }

            if (existingComputer) {
                if (!isCaTrusted) {
                    QReadLocker computerLock(&existingComputer->lock);
                    if (!existingComputer->serverCert.isNull() && existingComputer->serverCert != checkedServerCert) {
                        // Host acquired a pinned cert after our initial check; verify over HTTPS
                        // before merging so we don't overwrite pairState with HTTP-only state.
                        certToVerify = existingComputer->serverCert;
                    }
                }

                if (certToVerify.isNull()) {
                    // Fold it into the existing PC
                    bool changed = existingComputer->update(*newComputer);

                    // Drop the lock before notifying
                    m_ComputerManager->m_Lock.unlock();

                    // For non-mDNS clients, let them know it succeeded
                    if (!m_Mdns) {
                        emit computerAddCompleted(true, false);
                    }

                    // Tell our client if something changed
                    if (changed) {
                        {
                            QReadLocker computerLock(&existingComputer->lock);
                            qInfo() << existingComputer->name << "is now at" << existingComputer->activeAddress.toString();
                        }
                        emit computerStateChanged(existingComputer);
                    }
                    break;
                }

                // Drop the lock before performing HTTPS re-verification
                m_ComputerManager->m_Lock.unlock();
            }
            else {
                // Diagnostic: every host that enters the list, with the identity it entered
                // under. Two entries for one computer can only mean two different identities,
                // which is not answerable from the screen.
                qInfo().nospace() << "[host-add] id=" << newComputer->uuid
                                  << " name=" << newComputer->name
                                  << " host-reported-id=" << newComputer->legacyUniqueId
                                  << " via=" << m_Address.toString()
                                  << (m_Listed ? " [listed by a paired host]" : m_Mdns ? " [mdns]" : " [manual]")
                                  << " local=" << newComputer->localAddress.toString()
                                  << " tailscale=" << newComputer->tailscaleAddress.toString();

                // Store this in our active sets
                m_ComputerManager->m_KnownHosts[newComputer->uuid] = newComputer;

                // Start polling if enabled (write lock required)
                m_ComputerManager->startPollingComputer(newComputer);

                // Drop the lock before notifying
                m_ComputerManager->m_Lock.unlock();

                // Phase Desk: no STUN lookup of the internet address here either (see above).

                // For non-mDNS clients, let them know it succeeded
                if (!m_Mdns) {
                    emit computerAddCompleted(true, false);
                }

                // Tell our client about this new PC
                emit computerStateChanged(newComputer);
                break;
            }

            checkedServerCert = certToVerify;
            http.setPreferHttps(false);
            http.setServerCert(checkedServerCert);
            serverInfo = fetchServerInfo(http);
            if (serverInfo.isEmpty()) {
                return;
            }

            NvComputer httpsComputer(http, serverInfo);
            if (httpsComputer.legacyUniqueId != newComputer->legacyUniqueId) {
                qWarning() << "HTTPS serverinfo uniqueid mismatch:" << httpsComputer.legacyUniqueId << "!=" << newComputer->legacyUniqueId;
                if (!m_Mdns) {
                    emit computerAddCompleted(false, false);
                }
                return;
            }
            httpsComputer.uuid = verified.serverId;
            httpsComputer.serverId = verified.serverId;
            newComputer->update(httpsComputer);
        }
    }

    ComputerManager* m_ComputerManager;
    QString m_Name;
    NvAddress m_Address;
    NvAddress m_MdnsIpv6Address;
    bool m_Mdns;
    bool m_AboutToQuit;
    bool m_Listed = false;
    QString m_ExpectedId;
    QStringList m_ListedAddresses;
};

void ComputerManager::addNewHost(NvAddress address, bool mdns, QString name, NvAddress mdnsIpv6Address)
{
    // Punt to a worker thread to avoid stalling the
    // UI while waiting for serverinfo query to complete
    PendingAddTask* addTask = new PendingAddTask(this, name, address, mdnsIpv6Address, mdns);
    QThreadPool::globalInstance()->start(addTask);
}

void ComputerManager::pdAddListedHost(NvAddress address, QString name, QString expectedId, QStringList listedAddresses)
{
    // As an announced host: nothing is shown when it does not answer from here.
    PendingAddTask* addTask = new PendingAddTask(this, name, address, NvAddress(), true);
    addTask->setListed(expectedId, listedAddresses);
    QThreadPool::globalInstance()->start(addTask);
}

namespace {
struct PdListedHost {
    QString name;
    QString id;
    quint16 port = 0;
    QStringList addresses;
};

// "NAME|ID|PORT|ADDR,ADDR;NAME|ID|PORT|ADDR" (host/src/lan_hosts_text.h). Anything that is not
// exactly that is left out: the text comes from another computer.
QVector<PdListedHost> pdParseListedHosts(const QString& text)
{
    static const QRegularExpression idShape(QStringLiteral("^[0-9A-Fa-f-]{8,64}$"));
    QVector<PdListedHost> out;
    if (text.size() > 8192) {
        return out;
    }
    const QStringList entries = text.split(';', Qt::SkipEmptyParts);
    for (const QString& entry : entries) {
        const QStringList parts = entry.split('|');
        if (parts.size() != 4 || !idShape.match(parts[1]).hasMatch()) {
            continue;
        }
        bool portOk = false;
        const uint port = parts[2].toUInt(&portOk);
        if (!portOk || port == 0 || port > 65535) {
            continue;
        }
        PdListedHost host;
        host.name = QUrl::fromPercentEncoding(parts[0].toUtf8()).left(96);
        host.id = parts[1];
        host.port = static_cast<quint16>(port);
        const QStringList addresses = parts[3].split(',', Qt::SkipEmptyParts);
        for (const QString& part : addresses) {
            QHostAddress a;
            if (!a.setAddress(part) || a.protocol() != QAbstractSocket::IPv4Protocol || a.toString() != part) continue;
            if (!PdNetwork::isPrivateV4(a) || a.isInSubnet(QHostAddress("169.254.0.0"), 16)) continue;
            if (!host.addresses.contains(part)) host.addresses.append(part);
            if (host.addresses.size() >= 8) break;
        }
        if (host.addresses.isEmpty()) {
            continue;
        }
        out.append(host);
        if (out.size() >= 16) break;
    }
    return out;
}
}

void ComputerManager::pdConsiderListedHosts(const QSharedPointer<NvComputer>& computer)
{
    QString text;
    QString listedBy;
    {
        QReadLocker lock(&computer->lock);
        if (computer->pairState != NvComputer::PS_PAIRED || computer->state != NvComputer::CS_ONLINE) {
            return;
        }
        text = computer->pdHosts;
        listedBy = computer->name;
    }
    if (text.isEmpty()) {
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QVector<PdListedHost> listed = pdParseListedHosts(text);
    for (const PdListedHost& host : listed) {
        QStringList withPort;
        for (const QString& a : host.addresses) {
            withPort.append(a + ":" + QString::number(host.port));
        }

        // Known already? By the id the host reports for itself.
        QSharedPointer<NvComputer> known;
        {
            QReadLocker lock(&m_Lock);
            for (const QSharedPointer<NvComputer>& c : std::as_const(m_KnownHosts)) {
                QReadLocker computerLock(&c->lock);
                if (c->legacyUniqueId.compare(host.id, Qt::CaseInsensitive) == 0 ||
                        c->uuid.compare(host.id, Qt::CaseInsensitive) == 0) {
                    known = c;
                    break;
                }
            }
        }

        if (known) {
            // Its other networks, next to the addresses it was reached at.
            bool changed = false;
            {
                QWriteLocker computerLock(&known->lock);
                for (const QString& s : std::as_const(withPort)) {
                    if (!known->seenAddresses.contains(s)) {
                        known->seenAddresses.append(s);
                        changed = true;
                    }
                }
                for (const QString& a : host.addresses) {
                    const NvAddress addr(a, host.port);
                    if (addr.isTailscaleRange() && known->tailscaleAddress.isNull()) {
                        known->tailscaleAddress = addr;
                        changed = true;
                    }
                }
            }
            if (changed) {
                qInfo() << "PC" << host.name << "is listed by" << listedBy << "with" << host.addresses.join(",");
                saveHost(known);
            }
            continue;
        }

        // Not known: ask it directly, at most once a minute.
        {
            QMutexLocker lock(&m_PdListedLock);
            const QString key = host.id.toUpper();
            if (now - m_PdListedTried.value(key, 0) < 60000) {
                continue;
            }
            m_PdListedTried[key] = now;
        }
        qInfo() << "PC" << host.name << "is listed by" << listedBy << "and not known here; asking it at"
                << host.addresses.join(",");
        for (const QString& a : host.addresses) {
            if (PdNetwork::isOwnHost(a)) {
                continue;   // this computer's own host
            }
            pdAddListedHost(NvAddress(a, host.port), host.name, host.id, withPort);
        }
    }
}

bool ComputerManager::setTailscaleAddress(QString uuid, QString tailscaleIp)
{
    if (uuid.isEmpty() || tailscaleIp.isEmpty()) {
        return false;
    }

    QSharedPointer<NvComputer> computer;
    {
        QReadLocker lock(&m_Lock);
        // Primary tiles are keyed by the bare uuid (aliasSuffix empty).
        computer = m_KnownHosts.value(uuid);
    }
    if (computer == nullptr) {
        return false;
    }

    bool changed = false;
    {
        QWriteLocker cLock(&computer->lock);
        uint16_t port = computer->localAddress.port() != 0
                            ? computer->localAddress.port()
                            : DEFAULT_HTTP_PORT;
        NvAddress newAddr(tailscaleIp, port);
        if (computer->tailscaleAddress != newAddr) {
            computer->tailscaleAddress = newAddr;
            changed = true;
        }
    }
    if (changed) {
        saveHost(computer);
        emit computerStateChanged(computer);   // refresh the tile (badge + dual IP)
    }
    return changed;
}

bool ComputerManager::setStageBackground(QString uuid, QString imagePath, bool lightTheme)
{
    if (uuid.isEmpty()) {
        return false;
    }

    QSharedPointer<NvComputer> computer;
    {
        QReadLocker lock(&m_Lock);
        computer = m_KnownHosts.value(uuid);
    }
    if (computer == nullptr) {
        return false;
    }

    {
        QWriteLocker cLock(&computer->lock);
        if (lightTheme) {
            computer->stageImagePathLight = imagePath;
            computer->stageImageLightSet = true;
        }
        else {
            computer->stageImagePath = imagePath;
        }
    }

    saveHost(computer);
    emit computerStateChanged(computer);
    return true;
}

bool ComputerManager::setStageOpacity(QString uuid, int percent)
{
    if (uuid.isEmpty()) {
        return false;
    }

    QSharedPointer<NvComputer> computer;
    {
        QReadLocker lock(&m_Lock);
        computer = m_KnownHosts.value(uuid);
    }
    if (computer == nullptr) {
        return false;
    }

    {
        QWriteLocker cLock(&computer->lock);
        computer->stageOpacity = percent;
    }

    saveHost(computer);
    emit computerStateChanged(computer);
    return true;
}

bool ComputerManager::setWakeMacAddress(QString uuid, QByteArray mac)
{
    if (uuid.isEmpty() || (!mac.isEmpty() && mac.size() != 6)) {
        return false;
    }

    QSharedPointer<NvComputer> computer;
    {
        QReadLocker lock(&m_Lock);
        computer = m_KnownHosts.value(uuid);
    }
    if (computer == nullptr) {
        return false;
    }

    {
        QWriteLocker cLock(&computer->lock);
        computer->wakeMacAddress = mac;
    }

    saveHost(computer);
    emit computerStateChanged(computer);
    return true;
}

bool ComputerManager::setHeldAsleep(QString uuid, bool held)
{
    if (uuid.isEmpty()) {
        return false;
    }

    QSharedPointer<NvComputer> computer;
    {
        QReadLocker lock(&m_Lock);
        computer = m_KnownHosts.value(uuid);
    }
    if (computer == nullptr) {
        return false;
    }

    {
        QWriteLocker cLock(&computer->lock);
        if (computer->heldAsleep == held) {
            return true;
        }
        computer->heldAsleep = held;
    }
    qInfo() << computer->name << (held ? "put to sleep by this client: held until Wake"
                                       : "no longer held asleep");

    // The polling thread notices on its next tick (within ~3 s) and marks the host offline.
    saveHost(computer);
    emit computerStateChanged(computer);
    return true;
}

QString ComputerManager::codecTestSummary()
{
    QList<QPair<QString, QString>> hosts;   // name, uuid
    {
        QReadLocker lock(&m_Lock);
        for (const QSharedPointer<NvComputer>& computer : std::as_const(m_KnownHosts)) {
            QReadLocker cLock(&computer->lock);
            const QPair<QString, QString> h(computer->name, computer->uuid);
            // A legacy alias clone shares its uuid with the host it was cloned from.
            bool seen = false;
            for (const auto& other : std::as_const(hosts)) {
                if (other.second == h.second) { seen = true; break; }
            }
            if (!seen) hosts.append(h);
        }
    }
    std::sort(hosts.begin(), hosts.end(), [](const QPair<QString, QString>& a, const QPair<QString, QString>& b) {
        return a.first.compare(b.first, Qt::CaseInsensitive) < 0;
    });
    QStringList lines;
    for (const auto& h : std::as_const(hosts)) {
        const QString s = CodecTest::summaryForHost(h.second, h.first);
        if (!s.isEmpty()) lines.append(s);
    }
    return lines.join(QLatin1Char('\n'));
}

QString ComputerManager::generatePinString()
{
    char* pin = LiGeneratePairingPin();
    if (pin == nullptr) {
        return {};
    }

    QString pinStr = QString::fromUtf8(pin);
    LiFreePairingPin(pin);
    return pinStr;
}

#include "computermanager.moc"


bool ComputerManager::setPreferredAddress(QString uuid, QString address, quint16 port)
{
    QSharedPointer<NvComputer> computer;
    {
        QReadLocker lock(&m_Lock);
        computer = m_KnownHosts.value(uuid);
    }
    if (computer == nullptr) {
        return false;
    }

    {
        QWriteLocker cLock(&computer->lock);
        computer->preferredAddress = address.isEmpty() ? NvAddress() : NvAddress(address, port);
        computer->sessionAddress = NvAddress();
        computer->sessionAuto = false;
        // Used from now on, not only from the next time the poller settles on it.
        if (!computer->preferredAddress.isNull()) {
            computer->activeAddress = computer->preferredAddress;
        }
    }

    saveHost(computer);
    emit computerStateChanged(computer);
    return true;
}
