#include "computermodel.h"
#include <QNetworkInterface>
#include "backend/pdnetwork.h"
#include <QSet>
#include "backend/boxartmanager.h"
#include "backend/codectest.h"
#include "backend/linkspeed.h"
#include "../TailscaleManager.h"
#include "settings/appsettings.h"
#include "settings/streamingpreferences.h"
#include "settings/theme.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QFileInfo>
#include <QDateTime>
#include <QSettings>
#include <QSysInfo>
#include <QRunnable>
#include <QThreadPool>
#include "backend/nvhttp.h"
#include <QPointer>
#include <QCoreApplication>
#include <QTimer>
#include <QUrl>

ComputerModel::ComputerModel(QObject* object)
    : QAbstractListModel(object)
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("hostUpdateIgnored"));
    for (const QString& uuid : settings.childKeys()) {
        m_IgnoredHostUpdates.insert(uuid, settings.value(uuid).toString());
    }
}

void ComputerModel::initialize(ComputerManager* computerManager)
{
    m_ComputerManager = computerManager;
    connect(m_ComputerManager, &ComputerManager::computerStateChanged,
            this, &ComputerModel::handleComputerStateChanged);
    connect(m_ComputerManager, &ComputerManager::pairingCompleted,
            this, &ComputerModel::handlePairingCompleted);

    m_Computers = m_ComputerManager->getComputers();
    bumpLayoutRevision();

    // Each theme has its own picture per host (13/10/2026): when the theme in force flips,
    // every card has to fetch the other one.
    m_StageLight = Theme::get()->light();
    connect(Theme::get(), &Theme::changed, this, [this]() {
        const bool l = Theme::get()->light();
        if (l == m_StageLight) return;
        m_StageLight = l;
        if (!m_Computers.isEmpty()) {
            emit dataChanged(createIndex(0, 0), createIndex(m_Computers.count() - 1, 0), { StageImageRole });
        }
    });
}

void ComputerModel::bumpLayoutRevision()
{
    m_LayoutRevision++;
    emit layoutRevisionChanged();
}

QString ComputerModel::uuidAt(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count())
        return QString();

    QReadLocker lock(&m_Computers[computerIndex]->lock);
    return m_Computers[computerIndex]->uuid;
}

int ComputerModel::indexOfUuid(const QString& uuid) const
{
    if (uuid.isEmpty())
        return -1;

    for (int i = 0; i < m_Computers.count(); i++) {
        QReadLocker lock(&m_Computers[i]->lock);
        if (m_Computers[i]->uuid == uuid)
            return i;
    }
    return -1;
}

QVariant ComputerModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid()) {
        return QVariant();
    }

    Q_ASSERT(index.row() >= 0 && index.row() < m_Computers.count());

    QSharedPointer<NvComputer> computer = m_Computers[index.row()];
    QReadLocker lock(&computer->lock);

    switch (role) {
    case NameRole:
        return computer->name;
    case OnlineRole:
        return computer->state == NvComputer::CS_ONLINE;
    case PairedRole:
        return computer->pairState == NvComputer::PS_PAIRED;
    case BusyRole:
        return computer->currentGameId != 0;
    case WakeableRole:
        return !computer->macAddress.isEmpty() || !computer->wakeMacAddress.isEmpty();
    case StatusUnknownRole:
        return computer->state == NvComputer::CS_UNKNOWN;
    case ServerSupportedRole:
        return computer->isSupportedServerVersion;
    case AddressRole: {
        // Prefer the currently active address (selected at runtime), then fall
        // back through the known addresses. Return an empty string if nothing
        // is known yet — QML displays "N/A" in that case.
        QString addr = computer->activeAddress.address();
        if (!addr.isEmpty()) return addr;
        addr = computer->localAddress.address();
        if (!addr.isEmpty()) return addr;
        addr = computer->remoteAddress.address();
        if (!addr.isEmpty()) return addr;
        addr = computer->manualAddress.address();
        if (!addr.isEmpty()) return addr;
        addr = computer->ipv6Address.address();
        return addr;
    }
    case GpuModelRole:
        return computer->gpuModel;
    case IsTailscaleCloneRole:
        return computer->aliasSuffix == QStringLiteral("tailscale");
    case PhysicalAddressRole:
        // The host's LAN endpoint (kept even when currently reached via Tailscale).
        return computer->localAddress.address();
    case TailscaleAddressRole:
        return computer->tailscaleAddress.address();
    case HasTailscaleRole:
        return !computer->tailscaleAddress.isNull();
    case TailscaleActiveRole:
        // True when the host is currently reached only through Tailscale (LAN down).
        return !computer->tailscaleAddress.isNull() &&
               computer->activeAddress == computer->tailscaleAddress;
    case ProfileCountRole:
        return HostProfileManager::get()->count(computer->uuid);
    case ActiveProfileSlotRole:
        return HostProfileManager::get()->active(computer->uuid);
    case ActiveProfileNameRole: {
        int a = HostProfileManager::get()->active(computer->uuid);
        return a >= 0 ? HostProfileManager::get()->name(computer->uuid, a) : QString();
    }
    case StageImageRole:
        // The theme in force's picture; Light falls back to Dark's until it has one of its own.
        return Theme::get()->light() && computer->stageImageLightSet ? computer->stageImagePathLight
                                                                     : computer->stageImagePath;
    case StageOpacityRole:
        // 0 is "never set" — every host saved before 6.0.0 — and reads as the default.
        // Clamped on the way out as well as on the way in: the floor has already moved once
        // (60 → 70) and a value stored under the old one must not draw below the new one.
        return computer->stageOpacity > 0
                   ? qBound(int(StageOpacityMin), computer->stageOpacity, 100)
                   : StageOpacityDefault;
    case AsleepRole:
        return computer->heldAsleep;
    case PyroWaveTestRole:
        return !(LiNormalizeServerCodecModes(computer->serverCodecModeSupport) & SCM_PYROWAVE) ? 0 : computer->pyrowaveTestable ? 2 : 1;
    case VirtualDisplayRole:
        return computer->virtualDisplayCapable;
    case VirtualDisplayReasonRole:
        return computer->virtualDisplayCapable ? QString() : computer->virtualDisplayUnavailable;
    case VirtualDisplayDetailRole:
        return computer->virtualDisplayCapable ? QString() : computer->virtualDisplayUnavailableDetail;
    case HostUpdateRole: {
        // Only for a paired host it answers for: the update is asked of it over the pairing.
        if (computer->pairState != NvComputer::PS_PAIRED || computer->state != NvComputer::CS_ONLINE) return QString();
        const QString update = computer->hostAppUpdate;
        return update.isEmpty() || m_IgnoredHostUpdates.value(computer->uuid) == update ? QString() : update;
    }
    case DetailsRole: {
        QString state, pairState;

        switch (computer->state) {
        case NvComputer::CS_ONLINE:
            state = tr("Online");
            break;
        case NvComputer::CS_OFFLINE:
            state = tr("Offline");
            break;
        default:
            state = tr("Unknown");
            break;
        }

        switch (computer->pairState) {
        case NvComputer::PS_PAIRED:
            pairState = tr("Paired");
            break;
        case NvComputer::PS_NOT_PAIRED:
            pairState = tr("Unpaired");
            break;
        default:
            pairState = tr("Unknown");
            break;
        }

        // Phase Desk: no public internet address (it is never used), and only the lines that
        // have something in them.
        const auto shown = [](const NvAddress& a) { return StreamingPreferences::shownAddress(a.toString()); };
        QString out = tr("Name: %1").arg(computer->name) + '\n' +
                      tr("Status: %1").arg(state) + '\n' +
                      tr("Connected through: %1").arg(computer->activeAddress.isNull() ? tr("Unknown") : shown(computer->activeAddress)) + '\n';
        if (!computer->localAddress.isNull())
            out += tr("Local network address: %1").arg(shown(computer->localAddress)) + '\n';
        if (!computer->manualAddress.isNull())
            out += tr("Address entered by hand: %1").arg(shown(computer->manualAddress)) + '\n';
        if (!computer->ipv6Address.isNull())
            out += tr("IPv6 address: %1").arg(shown(computer->ipv6Address)) + '\n';
        out += tr("MAC address: %1").arg(computer->macAddress.isEmpty() ? tr("Unknown") : QString(computer->macAddress.toHex(':'))) + '\n';
        if (!computer->wakeMacAddress.isEmpty())
            out += tr("Also wakes with: %1").arg(QString(computer->wakeMacAddress.toHex(':'))) + '\n';
        out += tr("Pairing: %1").arg(pairState) + '\n';
        out += tr("Session: %1").arg(computer->state != NvComputer::CS_ONLINE ? tr("Unknown")
                                     : computer->currentGameId != 0 ? tr("Running") : tr("None")) + '\n';
        out += tr("ID: %1").arg(computer->serverId.isEmpty() ? computer->uuid : computer->serverId);
        return out;
    }
    case UuidRole:
        return computer->uuid;
    default:
        return QVariant();
    }
}

int ComputerModel::rowCount(const QModelIndex& parent) const
{
    // We should not return a count for valid index values,
    // only the parent (which will not have a "valid" index).
    if (parent.isValid()) {
        return 0;
    }

    return m_Computers.count();
}

QHash<int, QByteArray> ComputerModel::roleNames() const
{
    QHash<int, QByteArray> names;

    names[NameRole] = "name";
    names[OnlineRole] = "online";
    names[PairedRole] = "paired";
    names[BusyRole] = "busy";
    names[WakeableRole] = "wakeable";
    names[StatusUnknownRole] = "statusUnknown";
    names[ServerSupportedRole] = "serverSupported";
    names[DetailsRole] = "details";
    names[AddressRole] = "address";
    names[GpuModelRole] = "gpuModel";
    names[IsTailscaleCloneRole] = "isTailscaleClone";
    names[PhysicalAddressRole] = "physicalAddress";
    names[TailscaleAddressRole] = "tailscaleAddress";
    names[HasTailscaleRole] = "hasTailscale";
    names[TailscaleActiveRole] = "tailscaleActive";
    names[ProfileCountRole] = "profileCount";
    names[ActiveProfileSlotRole] = "activeProfileSlot";
    names[ActiveProfileNameRole] = "activeProfileName";
    names[StageImageRole] = "stageImage";
    names[StageOpacityRole] = "stageOpacity";
    names[AsleepRole] = "asleep";
    names[PyroWaveTestRole] = "pyroWaveTest";
    names[VirtualDisplayRole] = "virtualDisplay";
    names[VirtualDisplayReasonRole] = "virtualDisplayReason";
    names[VirtualDisplayDetailRole] = "virtualDisplayDetail";
    names[HostUpdateRole] = "hostUpdate";
    names[UuidRole] = "uuid";

    return names;
}

void ComputerModel::deleteComputer(QString uuid)
{
    for (int i = 0; i < m_Computers.count(); i++) {
        if (m_Computers[i]->uuid == uuid) {
            beginRemoveRows(QModelIndex(), i, i);

            if (uuid == m_PairingComputerUuid) {
                m_PairingComputerUuid.clear();
            }

            m_ComputerManager->deleteHost(m_Computers[i]);

            // Remove the item from our model
            m_Computers.removeAt(i);

            endRemoveRows();
            bumpLayoutRevision();
            break;
        }
    }
}

// Phase Desk's screens name a PC by its row.
void ComputerModel::deleteComputer(int computerIndex)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) {
        return;
    }

    deleteComputer(m_Computers[computerIndex]->uuid);
}

/*
 * ⚠️ The result of wake() used to go straight in the bin, and the wake dialog paid for it.
 *
 * NvComputer::wake() already answers a real question — did at least one datagram leave this
 * machine? — and it can say no for reasons the user can act on: no MAC address stored for
 * this host, every send refused. It is also not instant: a host saved by NAME goes through a
 * blocking QHostInfo::fromName() in the middle of the address sweep. With the answer thrown
 * away, a host with no MAC sat under a spinner for the full two-and-a-half minute give-up.
 *
 * Reported the same way the connection test does it — QObject + queued signal back to the
 * GUI thread — because run() is on a thread-pool thread and nothing here may touch the UI.
 */
class DeferredWakeHostTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    DeferredWakeHostTask(QSharedPointer<NvComputer> computer, const QString& uuid)
        : m_Computer(computer), m_Uuid(uuid) {}

    void run()
    {
        emit wakeCompleted(m_Uuid, m_Computer->wake());
    }

signals:
    void wakeCompleted(const QString& uuid, bool sent);

private:
    QSharedPointer<NvComputer> m_Computer;
    QString m_Uuid;
};

void ComputerModel::wakeComputer(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;

    // Wake is the one way back from heldAsleep: polling resumes with it, so the
    // wake flow sees the host come online. If someone else already woke it, the magic packet
    // lands on an awake NIC and does nothing, and the next poll finds it online.
    const QString uuid = uuidAt(computerIndex);
    m_ComputerManager->setHeldAsleep(uuid, false);

    // Answered with the row the host has when the packet is away, not the one it had when it
    // was asked for: see layoutRevision.
    DeferredWakeHostTask* wakeTask = new DeferredWakeHostTask(m_Computers[computerIndex], uuid);
    QObject::connect(wakeTask, &DeferredWakeHostTask::wakeCompleted, this,
                     [this](const QString& uuid, bool sent) {
                         const int idx = indexOfUuid(uuid);
                         if (idx >= 0)
                             emit wakeCompleted(idx, sent);
                     });
    QThreadPool::globalInstance()->start(wakeTask);
}

void ComputerModel::renameComputer(QString uuid, QString name)
{
    for (int i = 0; i < m_Computers.count(); i++) {
        if (m_Computers[i]->uuid == uuid) {
            m_ComputerManager->renameHost(m_Computers[i], name);
            break;
        }
    }
}

// Phase Desk's screens name a PC by its row.
void ComputerModel::renameComputer(int computerIndex, QString name)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) {
        return;
    }

    m_ComputerManager->renameHost(m_Computers[computerIndex], name);
}

QString ComputerModel::generatePinString()
{
    return m_ComputerManager->generatePinString();
}

class DeferredTestConnectionTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    void run()
    {
        unsigned int portTestResult = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443, ML_PORT_FLAG_ALL);
        if (portTestResult == ML_TEST_RESULT_INCONCLUSIVE) {
            emit connectionTestCompleted(-1, QString());
        }
        else {
            char blockedPorts[512];
            LiStringifyPortFlags(portTestResult, "\n", blockedPorts, sizeof(blockedPorts));
            emit connectionTestCompleted(portTestResult, QString(blockedPorts));
        }
    }

signals:
    void connectionTestCompleted(int result, QString blockedPorts);
};

void ComputerModel::testConnectionForComputer(int)
{
    DeferredTestConnectionTask* testConnectionTask = new DeferredTestConnectionTask();
    QObject::connect(testConnectionTask, &DeferredTestConnectionTask::connectionTestCompleted,
                     this, &ComputerModel::connectionTestCompleted);
    QThreadPool::globalInstance()->start(testConnectionTask);
}

void ComputerModel::quitRunningApp(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    m_ComputerManager->quitRunningApp(m_Computers[computerIndex]);
}

void ComputerModel::pairComputer(int computerIndex, QString pin)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());

    m_PairingComputerUuid = m_Computers[computerIndex]->uuid;
    m_ComputerManager->pairHost(m_Computers[computerIndex], pin);
}

void ComputerModel::handlePairingCompleted(QSharedPointer<NvComputer> computer, QString error)
{
    if (computer->uuid != m_PairingComputerUuid) {
        return;
    }

    m_PairingComputerUuid.clear();
    emit pairingCompleted(error.isEmpty() ? QVariant() : error);
}

// The probe itself (netlink and a route lookup): run on the thread pool, never the UI thread.
static QVariantMap probeLink(const QString& name, const QString& address)
{
    QVariantMap out;
    out[QStringLiteral("usable")] = false;
    out[QStringLiteral("mbps")]   = 0;
    if (address.isEmpty()) return out;

    LinkSpeed::Info info = LinkSpeed::probeForHost(QHostAddress(address));

    static const char* const kStatus[] = { "wired", "wireless", "virtual", "nolinkspeed", "unavailable" };
    out[QStringLiteral("status")]  = QString::fromLatin1(kStatus[static_cast<int>(info.status)]);
    out[QStringLiteral("mbps")]    = static_cast<qulonglong>(info.mbps);
    out[QStringLiteral("adapter")] = info.adapterName;
    out[QStringLiteral("reason")]  = info.reason;
    out[QStringLiteral("usable")]  = info.usable();

    // Logged on every probe: this is the number the whole host-matching feature rests on,
    // and it changes with the dock, the cable and the network the handheld is on.
    qInfo() << "Local link to" << name << "via" << address << "→"
            << (info.usable() ? QString::number(info.mbps) + " Mbps" : QStringLiteral("unusable"))
            << "[" << out[QStringLiteral("status")].toString() << "]"
            << "adapter:" << (info.adapterName.isEmpty() ? QStringLiteral("(none)") : info.adapterName)
            << (info.reason.isEmpty() ? QString() : "— " + info.reason);
    return out;
}

void ComputerModel::probeLocalLinkAsync(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid, name, address;
    {
        QReadLocker lock(&computer->lock);
        uuid    = computer->uuid;
        name    = computer->name;
        address = computer->activeAddress.address();
    }
    QPointer<ComputerModel> self(this);
    QThreadPool::globalInstance()->start([self, uuid, name, address]() {
        const QVariantMap result = probeLink(name, address);
        // Delivered on the UI thread, and only if the model is still there.
        QMetaObject::invokeMethod(qApp, [self, uuid, result]() {
            if (self) emit self->localLinkReady(uuid, result);
        }, Qt::QueuedConnection);
    });
}

QVariantMap ComputerModel::hostWakeMacs(int computerIndex) const
{
    QVariantMap out;
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return out;

    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QReadLocker lock(&computer->lock);
    out["reported"] = computer->macAddress.isEmpty() ? QString()
                                                     : QString(computer->macAddress.toHex(':')).toUpper();
    out["extra"] = computer->wakeMacAddress.isEmpty() ? QString()
                                                      : QString(computer->wakeMacAddress.toHex(':')).toUpper();
    return out;
}

bool ComputerModel::setHostWakeMac(int computerIndex, const QString& text)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return false;

    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
    }
    if (uuid.isEmpty()) return false;

    QString digits = text.trimmed();
    digits.remove(':').remove('-').remove('.').remove(' ');

    QByteArray mac;
    if (!digits.isEmpty()) {
        static const QRegularExpression hex12(QStringLiteral("^[0-9A-Fa-f]{12}$"));
        if (!hex12.match(digits).hasMatch()) return false;
        mac = QByteArray::fromHex(digits.toLatin1());
        // All zeros is what Sunshine reports when it has no MAC; the low bit of the first byte
        // marks a group address, which no network card has.
        if (mac == QByteArray(6, '\0') || (quint8(mac[0]) & 0x01)) return false;
    }

    if (!m_ComputerManager->setWakeMacAddress(uuid, mac)) return false;

    // The Wake tile depends on it (WakeableRole): repaint now, not on the next poll.
    QModelIndex idx = createIndex(computerIndex, 0);
    emit dataChanged(idx, idx, { WakeableRole, DetailsRole });
    return true;
}

QString ComputerModel::codecTestSummary(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return QString();
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid, name;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
        name = computer->name;
    }
    return CodecTest::summaryForHost(uuid, name);
}

void ComputerModel::retestCodecs(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid, name;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
        name = computer->name;
    }
    qInfo() << "Codec test: results for" << name << "cleared; its next stream tests again";
    CodecTest::forgetHost(uuid);
}

bool ComputerModel::heldAsleep(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return false;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QReadLocker lock(&computer->lock);
    return computer->heldAsleep;
}

QVariantList ComputerModel::records() const
{
    static const struct { int role; const char* key; } k_Fields[] = {
        { NameRole, "name" }, { OnlineRole, "online" }, { PairedRole, "paired" }, { BusyRole, "busy" },
        { StatusUnknownRole, "statusUnknown" }, { WakeableRole, "wakeable" },
        { ServerSupportedRole, "serverSupported" }, { AddressRole, "address" }, { PyroWaveTestRole, "pyroWaveTest" },
        { VirtualDisplayRole, "virtualDisplay" }, { HostUpdateRole, "hostUpdate" },
        { VirtualDisplayReasonRole, "virtualDisplayReason" }, { VirtualDisplayDetailRole, "virtualDisplayDetail" },
    };
    QVariantList out;
    out.reserve(m_Computers.count());
    for (int i = 0; i < m_Computers.count(); ++i) {
        const QModelIndex idx = index(i, 0);
        QVariantMap m;
        m.insert(QStringLiteral("index"), i);
        m.insert(QStringLiteral("uuid"), uuidAt(i));
        for (const auto& f : k_Fields)
            m.insert(QLatin1String(f.key), data(idx, f.role));
        out.append(m);
    }
    return out;
}

QString ComputerModel::detailsAt(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return QString();
    return data(index(computerIndex, 0), DetailsRole).toString();
}

void ComputerModel::handleComputerStateChanged(QSharedPointer<NvComputer> computer)
{
    QVector<QSharedPointer<NvComputer>> newComputerList = m_ComputerManager->getComputers();

    // Reset the model if the structural layout of the list has changed
    if (m_Computers != newComputerList) {
        beginResetModel();
        m_Computers = newComputerList;
        endResetModel();
        bumpLayoutRevision();
    }
    else {
        // Let the view know that this specific computer changed
        int index = m_Computers.indexOf(computer);
        if (index >= 0) {
            emit dataChanged(createIndex(index, 0), createIndex(index, 0));
        }
    }
}

void ComputerModel::ignoreHostUpdate(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count())
        return;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid, version;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
        version = computer->hostAppUpdate;
    }
    if (version.isEmpty()) return;
    m_IgnoredHostUpdates.insert(uuid, version);
    QSettings().setValue(QStringLiteral("hostUpdateIgnored/") + uuid, version);
    emit dataChanged(index(computerIndex, 0), index(computerIndex, 0));
}

void ComputerModel::requestHostUpdate(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count())
        return;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid, version, name;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
        version = computer->hostAppUpdate;
        name = computer->name;
    }
    if (version.isEmpty()) return;
    QPointer<ComputerModel> self(this);
    QThreadPool::globalInstance()->start([self, computer, uuid, version, name]() {
        bool ok = false;
        QString message;
        try {
            NvHTTP http(computer.data());
            http.installHostUpdate(version);
            ok = true;
            message = tr("%1 is installing Phase Desk Host %2. It restarts by itself in a minute.").arg(name, version);
        } catch (const GfeHttpResponseException& e) {
            if (e.getStatusCode() == 403) {
                message = tr("This device isn't allowed to change host settings. To allow it, open the host's web interface, "
                             "go to Devices, and turn on \"Change host settings\" for this device.");
            } else if (e.getStatusCode() == 404) {
                message = tr("The host application on %1 can't be updated from here.").arg(name);
            } else {
                message = QString::fromUtf8(e.getStatusMessage());
            }
        } catch (const QtNetworkReplyException& e) {
            message = e.toQString();
        }
        QMetaObject::invokeMethod(qApp, [self, uuid, ok, message]() {
            if (self) emit self->hostUpdateResult(uuid, ok, message);
        }, Qt::QueuedConnection);
    });
}

void ComputerModel::requestStopHost(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count())
        return;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid, name;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
        name = computer->name;
    }
    QPointer<ComputerModel> self(this);
    QThreadPool::globalInstance()->start([self, computer, uuid, name]() {
        bool ok = false;
        QString message;
        try {
            NvHTTP http(computer.data());
            http.stopHost();
            ok = true;
            message = tr("Phase Desk Host on %1 is stopping.").arg(name);
        } catch (const GfeHttpResponseException& e) {
            if (e.getStatusCode() == 404) {
                message = tr("The host application on %1 can't be stopped from here. Update Phase Desk Host on it first.").arg(name);
            } else {
                message = QString::fromUtf8(e.getStatusMessage());
            }
        } catch (const QtNetworkReplyException& e) {
            message = e.toQString();
        }
        QMetaObject::invokeMethod(qApp, [self, uuid, ok, message]() {
            if (self) emit self->hostStopResult(uuid, ok, message);
        }, Qt::QueuedConnection);
    });
}

void ComputerModel::requestIdleTimeout(int computerIndex, int setMinutes)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count())
        return;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
    }
    QPointer<ComputerModel> self(this);
    QThreadPool::globalInstance()->start([self, computer, uuid, setMinutes]() {
        bool ok = false, canChange = false;
        int minutes = 0;
        QString error;
        try {
            NvHTTP http(computer.data());
            minutes = http.idleTimeout(setMinutes, &canChange);
            ok = true;
        } catch (const GfeHttpResponseException& e) {
            if (e.getStatusCode() == 404) {
                error = tr("The host application on this computer doesn't offer a session idle timeout.");
            } else if (e.getStatusCode() == 403) {
                error = tr("This device isn't allowed to change host settings. To allow it, open the host's web interface, "
                           "go to Devices, and turn on \"Change host settings\" for this device.");
            } else {
                error = e.toQString();
            }
        } catch (const QtNetworkReplyException& e) {
            error = e.toQString();
        }
        QMetaObject::invokeMethod(qApp, [self, uuid, ok, minutes, canChange, error]() {
            if (self) emit self->idleTimeoutReceived(uuid, ok, minutes, canChange, error);
        }, Qt::QueuedConnection);
    });
}

void ComputerModel::requestConnectionLog(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count())
        return;
    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];
    QString uuid;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
    }
    QPointer<ComputerModel> self(this);
    QThreadPool::globalInstance()->start([self, computer, uuid]() {
        bool ok = false, enabled = true;
        QVariantList entries;
        QString error;
        try {
            NvHTTP http(computer.data());
            entries = http.connectionLog(&enabled);
            ok = true;
        } catch (const GfeHttpResponseException& e) {
            if (e.getStatusCode() == 404) {
                error = tr("The host application on this computer doesn't offer a connection log.");
            } else if (e.getStatusCode() == 403) {
                error = tr("This device isn't allowed to see the connection log. To allow it, open the host's web interface, "
                           "go to Devices, and turn on \"Change host settings\" for this device.");
            } else {
                error = e.toQString();
            }
        } catch (const QtNetworkReplyException& e) {
            error = e.toQString();
        }
        QMetaObject::invokeMethod(qApp, [self, uuid, ok, enabled, entries, error]() {
            if (self) emit self->connectionLogReceived(uuid, ok, enabled, entries, error);
        }, Qt::QueuedConnection);
    });
}

// ── Per-host streaming profiles (StreamLight 4.0.0) ──────────────────────────
int ComputerModel::hostProfileCount(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return 0;
    return HostProfileManager::get()->count(m_Computers[computerIndex]->uuid);
}

int ComputerModel::hostActiveProfile(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return -1;
    return HostProfileManager::get()->active(m_Computers[computerIndex]->uuid);
}

void ComputerModel::setHostActiveProfile(int computerIndex, int slot)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    HostProfileManager::get()->setActive(m_Computers[computerIndex]->uuid, slot);
    QModelIndex idx = index(computerIndex, 0);
    emit dataChanged(idx, idx, { ProfileCountRole, ActiveProfileSlotRole, ActiveProfileNameRole });
}

QString ComputerModel::hostProfileName(int computerIndex, int slot) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return QString();
    return HostProfileManager::get()->name(m_Computers[computerIndex]->uuid, slot);
}

void ComputerModel::setHostProfileName(int computerIndex, int slot, const QString& name)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    HostProfileManager::get()->setName(m_Computers[computerIndex]->uuid, slot, name);
    QModelIndex idx = index(computerIndex, 0);
    emit dataChanged(idx, idx, { ProfileCountRole, ActiveProfileSlotRole, ActiveProfileNameRole });
}

QVariantMap ComputerModel::hostProfileSettings(int computerIndex, int slot) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return QVariantMap();
    return appOverrideToMap(HostProfileManager::get()->settings(m_Computers[computerIndex]->uuid, slot));
}

void ComputerModel::setHostProfileSettings(int computerIndex, int slot, const QVariantMap& ov)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    HostProfileManager::get()->setSettings(m_Computers[computerIndex]->uuid, slot, appOverrideFromMap(ov));

    // ⚠️ This was the one profile mutator that told nobody. Its six siblings — setActive,
    // cycle, setName, add, remove — all emit; changing a setting *inside* the active profile
    // did not, so the card went on promising a link switch that the profile had just turned
    // off, until something unrelated (leaving the page and coming back) happened to
    // re-evaluate the binding. The slot and the name are unchanged here, but they are what
    // the QML re-reads the override on, so they are the roles to announce.
    QModelIndex idx = index(computerIndex, 0);
    emit dataChanged(idx, idx, { ProfileCountRole, ActiveProfileSlotRole, ActiveProfileNameRole });
}

int ComputerModel::addHostProfile(int computerIndex)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return -1;
    int slot = HostProfileManager::get()->add(m_Computers[computerIndex]->uuid);
    QModelIndex idx = index(computerIndex, 0);
    emit dataChanged(idx, idx, { ProfileCountRole, ActiveProfileSlotRole, ActiveProfileNameRole });
    return slot;
}

void ComputerModel::removeHostProfile(int computerIndex, int slot)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    HostProfileManager::get()->remove(m_Computers[computerIndex]->uuid, slot);
    QModelIndex idx = index(computerIndex, 0);
    emit dataChanged(idx, idx, { ProfileCountRole, ActiveProfileSlotRole, ActiveProfileNameRole });
}

QSize ComputerModel::fixedDisplaySize(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return {};
    QString uuid;
    int desktop = 0;
    {
        QReadLocker lock(&m_Computers[computerIndex]->lock);
        uuid = m_Computers[computerIndex]->uuid;
        for (const NvApp& app : m_Computers[computerIndex]->appList) {
            if (app.name.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0) { desktop = app.id; break; }
        }
    }
    const QScopedPointer<StreamingPreferences> p(AppSettingsManager::get()->buildPrefs(StreamingPreferences::get(), uuid, desktop));
    return p->matchScreenResolution ? QSize() : QSize(p->width, p->height);
}

QVariantMap ComputerModel::runningAppFor(int computerIndex) const
{
    QVariantMap out;
    if (computerIndex < 0 || computerIndex >= m_Computers.count())
        return out;

    QSharedPointer<NvComputer> computer = m_Computers[computerIndex];

    QString name, shows;
    int appId = 0;
    {
        QReadLocker lock(&computer->lock);
        shows = computer->runningDisplay;
        // ⚠️ Online first: currentGameId is whatever the last serverinfo said, and a host that
        // has since gone away would otherwise keep offering to resume a session it cannot hold.
        if (computer->state != NvComputer::CS_ONLINE || computer->currentGameId == 0)
            return out;
        for (const NvApp& app : computer->appList) {
            if (app.id == computer->currentGameId) {
                name = app.name;
                appId = app.id;
                break;
            }
        }
    }

    if (name.isEmpty())
        return out;

    out[QStringLiteral("name")] = name;
    // For launch()'s vdMode: 1 = a virtual display, 0 = the computer's own, -1 = the host decides.
    out[QStringLiteral("vdMode")] = shows == QLatin1String("virtual") ? 1 : shows == QLatin1String("desktop") ? 0 : -1;
    // The cache only, never a fetch, and the shared placeholder when the picture is not on
    // disk.
    QUrl cover = BoxArtManager::cachedBoxArt(computer.data(), appId);
    out[QStringLiteral("cover")] = cover.isEmpty()
                                   ? QStringLiteral("qrc:/res/no_app_image.png")
                                   : cover.toString();
    return out;
}

QString ComputerModel::formatAgo(const QDateTime& utcStamp)
{
    if (!utcStamp.isValid())
        return QString();

    // Same vocabulary the host's own LASTSESSION reply used, so the card reads the way it
    // always has even though nothing about it comes from the host any more.
    const qint64 mins = utcStamp.secsTo(QDateTime::currentDateTimeUtc()) / 60;

    if (mins < 1)   return QObject::tr("just now");
    if (mins < 60)  return QObject::tr("%1 min ago").arg(mins);

    const qint64 hours = mins / 60;
    if (hours < 24) return QObject::tr("%1 h ago").arg(hours);

    const qint64 days = hours / 24;
    if (days == 1)  return QObject::tr("yesterday");
    if (days < 30)  return QObject::tr("%1 days ago").arg(days);

    // Past a month the exact figure stops meaning anything — what matters is that it has
    // been a while.
    const qint64 months = days / 30;
    return months <= 1 ? QObject::tr("a month ago") : QObject::tr("%1 months ago").arg(months);
}

#include "computermodel.moc"


// ── Phase Desk: per-PC network choice ────────────────────────────────────────────────────
QString ComputerModel::networkLabel(QString address) const
{
    switch (PdNetwork::classify(address)) {
    case PdNetwork::Local:     return tr("Local Network");
    case PdNetwork::IPv6:      return tr("Local Network (IPv6)");
    case PdNetwork::ZeroTier:  return QStringLiteral("ZeroTier");
    case PdNetwork::Tailscale: return QStringLiteral("Tailscale");
    case PdNetwork::Public:    return tr("Internet");
    default:                   return tr("Other Network");
    }
}

QVariantList ComputerModel::networkChoices(int computerIndex) const
{
    QVariantList out;
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return out;
    QSharedPointer<NvComputer> c = m_Computers[computerIndex];
    const QVector<NvAddress> addrs = c->uniqueAddresses();
    NvAddress active, pref, sess; bool sessAuto;
    {
        QReadLocker lock(&c->lock);
        active = c->activeAddress; pref = c->preferredAddress; sess = c->sessionAddress; sessAuto = c->sessionAuto;
    }
    QSet<QString> seen;
    for (const NvAddress& a : addrs) {
        if (a.isNull() || seen.contains(a.address())) continue;
        // Offered: the local network, ZeroTier and Tailscale. Never a VPN app's adapter or
        // an unknown route ("Other"), the public internet address, or IPv6 link-local.
        const auto kind = PdNetwork::classify(a.address());
        if (kind == PdNetwork::Other || kind == PdNetwork::Public) continue;
        if (QHostAddress(a.address()).isInSubnet(QHostAddress("fe80::"), 10)) continue;
        seen.insert(a.address());
        QVariantMap m;
        m["address"] = a.address();
        m["port"] = a.port();
        m["label"] = networkLabel(a.address());
        m["active"] = (a == active);
        m["isDefault"] = (!pref.isNull() && a == pref);
        m["chosen"] = !sessAuto && (sess.isNull() ? (!pref.isNull() && a == pref) : a == sess);
        out.append(m);
    }
    return out;
}

// The host's own web interface (Sunshine-family hosts serve it on HTTPS, one port above the
// pairing port: 47990 by default), at the address this computer is reached on.
QString ComputerModel::webInterfaceUrl(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return QString();
    QSharedPointer<NvComputer> c = m_Computers[computerIndex];
    QReadLocker lock(&c->lock);
    const NvAddress a = !c->activeAddress.isNull() ? c->activeAddress
                      : !c->preferredAddress.isNull() ? c->preferredAddress
                      : c->localAddress;
    if (a.isNull()) return QString();
    QString host = a.address();
    if (host.contains(QLatin1Char(':')) && !host.startsWith(QLatin1Char('['))) {
        host = QLatin1Char('[') + host + QLatin1Char(']');     // IPv6
    }
    const int port = (a.port() != 0 ? a.port() : 47989) + 1;
    return QStringLiteral("https://%1:%2/").arg(host).arg(port);
}

QString ComputerModel::defaultNetworkAddress(int computerIndex) const
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return QString();
    QSharedPointer<NvComputer> c = m_Computers[computerIndex];
    QReadLocker lock(&c->lock);
    return c->preferredAddress.isNull() ? QString() : c->preferredAddress.address();
}

void ComputerModel::useNetwork(int computerIndex, QString address, int port)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    QSharedPointer<NvComputer> c = m_Computers[computerIndex];
    {
        QWriteLocker lock(&c->lock);
        c->preferTailscaleAddress = false;
        if (address.isEmpty()) {
            c->sessionAddress = NvAddress();
            c->sessionAuto = true;
        }
        else {
            c->sessionAddress = NvAddress(address, quint16(port));
            c->sessionAuto = false;
            c->activeAddress = c->sessionAddress;
        }
    }
    emit dataChanged(createIndex(computerIndex, 0), createIndex(computerIndex, 0));
    m_ComputerManager->startPolling();
}

void ComputerModel::setDefaultNetwork(int computerIndex, QString address, int port)
{
    if (computerIndex < 0 || computerIndex >= m_Computers.count()) return;
    QSharedPointer<NvComputer> c = m_Computers[computerIndex];
    QString uuid;
    {
        QReadLocker lock(&c->lock);
        uuid = c->uuid;
    }
    m_ComputerManager->setPreferredAddress(uuid, address, quint16(port));
}
