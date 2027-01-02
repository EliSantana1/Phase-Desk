#include "nvcomputer.h"
#include "nvapp.h"
#include "settings/compatfetcher.h"
#include "settings/playtime.h"
#include "pdnetwork.h"

#include <QRegularExpression>
#include <QUdpSocket>
#include <QTcpSocket>
#include <QHostInfo>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QSet>
#include <QMap>
#include <QDebug>

#include <algorithm>
#include <utility>

#define SER_NAME "hostname"
#define SER_UUID "uuid"
#define SER_SERVERID "serverid"
#define SER_MAC "mac"
#define SER_LOCALADDR "localaddress"
#define SER_LOCALPORT "localport"
#define SER_REMOTEADDR "remoteaddress"
#define SER_REMOTEPORT "remoteport"
#define SER_MANUALADDR "manualaddress"
#define SER_MANUALPORT "manualport"
#define SER_IPV6ADDR "ipv6address"
#define SER_IPV6PORT "ipv6port"
#define SER_APPLIST "apps"
#define SER_SRVCERT "srvcert"
#define SER_CUSTOMNAME "customname"
#define SER_NVIDIASOFTWARE "nvidiasw"
#define SER_ALIASSUFFIX "aliassuffix"
#define SER_ADDRESSPINNED "addresspinned"
#define SER_TAILSCALEADDR "tailscaleaddress"
#define SER_TAILSCALEPORT "tailscaleport"
#define SER_STAGEIMAGE "stageimage"
#define SER_STAGEIMAGE_LIGHT "stageimagelight"
// Written by 7.0.0's development builds, no longer read: removed from each host on its next save.
#define SER_STAGEPICOPACITY_OLD "stagepictureopacity"
#define SER_STAGESEED_OLD "stageseed"
#define SER_STAGEFROM_OLD "stagefrom"
#define SER_STAGETO_OLD "stageto"
#define SER_STAGEOPACITY "stageopacity"
#define SER_STENABLED_OLD "streamtweakenabled"   // removed on the next save
#define SER_HELDASLEEP "heldasleep"
#define SER_WAKEMAC "wakemac"
#define SER_PD_PREFADDR "pdpreferredaddress"
#define SER_PD_PREFPORT "pdpreferredport"
#define SER_PD_SEEN "pdseenaddresses"
#define SER_PD_VDCAPABLE "pdvirtualdisplay"
#define SER_PD_VDREASON "pdvirtualdisplayunavailable"
#define SER_PD_VDDETAIL "pdvirtualdisplayunavailabledetail"

NvComputer::NvComputer(QSettings& settings)
{
    this->name = settings.value(SER_NAME).toString();
    this->uuid = settings.value(SER_UUID).toString();
    this->serverId = settings.value(SER_SERVERID).toString();
    this->hasCustomName = settings.value(SER_CUSTOMNAME).toBool();
    this->macAddress = settings.value(SER_MAC).toByteArray();
    if (this->macAddress.size() != 6 || this->macAddress == QByteArray(6, '\0')) {
        this->macAddress.clear();
    }
    this->wakeMacAddress = settings.value(SER_WAKEMAC).toByteArray();
    this->preferredAddress = NvAddress(settings.value(SER_PD_PREFADDR).toString(),
                                       settings.value(SER_PD_PREFPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->seenAddresses = settings.value(SER_PD_SEEN).toStringList();
    this->virtualDisplayKnown = settings.contains(SER_PD_VDCAPABLE);
    this->virtualDisplayCapable = settings.value(SER_PD_VDCAPABLE, false).toBool();
    this->virtualDisplayUnavailable = settings.value(SER_PD_VDREASON).toString();
    this->virtualDisplayUnavailableDetail = settings.value(SER_PD_VDDETAIL).toString();
    this->localAddress = NvAddress(settings.value(SER_LOCALADDR).toString(),
                                   settings.value(SER_LOCALPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->remoteAddress = NvAddress(settings.value(SER_REMOTEADDR).toString(),
                                    settings.value(SER_REMOTEPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->ipv6Address = NvAddress(settings.value(SER_IPV6ADDR).toString(),
                                  settings.value(SER_IPV6PORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->manualAddress = NvAddress(settings.value(SER_MANUALADDR).toString(),
                                    settings.value(SER_MANUALPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->tailscaleAddress = NvAddress(settings.value(SER_TAILSCALEADDR).toString(),
                                       settings.value(SER_TAILSCALEPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->serverCert = this->isCaTrustedIdentity() ? QSslCertificate() : QSslCertificate(settings.value(SER_SRVCERT).toByteArray());
    this->isNvidiaServerSoftware = settings.value(SER_NVIDIASOFTWARE).toBool();
    this->aliasSuffix = settings.value(SER_ALIASSUFFIX).toString();
    this->isAddressPinned = settings.value(SER_ADDRESSPINNED, false).toBool();
    this->stageImagePath = settings.value(SER_STAGEIMAGE).toString();
    // Absent until the Light theme gets a picture of its own: present-but-empty means "none".
    this->stageImageLightSet = settings.contains(SER_STAGEIMAGE_LIGHT);
    this->stageImagePathLight = settings.value(SER_STAGEIMAGE_LIGHT).toString();
    // Absent on every host saved before 6.0.0: 0, which means "use the default".
    this->stageOpacity   = settings.value(SER_STAGEOPACITY, 0).toInt();
    this->heldAsleep     = settings.value(SER_HELDASLEEP, false).toBool();

    // Migration: older builds could persist a Tailscale-range IP into the LAN/remote/v6
    // slots (the host reports its Tailscale-interface IP as LocalIP when reached over
    // Tailscale). Such an address answers from everywhere, so it pinned the poller to the
    // slow 100.x path and never fell back to the real LAN — surviving restarts and only
    // fixable by typing the LAN IP by hand. Reclaim any such address into the Tailscale
    // fallback slot and clear the LAN/remote slot so route selection prefers the LAN again.
    // Pinned hosts (legacy Tailscale clones) reach the PC only through their manual
    // address, so leave them untouched.
    //
    // Loopback gets the same treatment but is DISCARDED rather than reclaimed: unlike a
    // Tailscale address it names the machine doing the asking, so it identifies no host.
    // Fresh serverinfo already rejects it, but a record written by an older build can still
    // carry one — which is precisely what a migration is for.
    //
    // `migratedOnLoad` is what makes any of this reach the disk. Without it the repair was
    // applied in memory and then immediately declared already-saved, because the loader
    // snapshots each host into m_LastSerializedHosts *after* this constructor has run: the
    // comparison that decides whether to write compared the healed value against itself and
    // always matched. The config stayed broken through every launch while the running app
    // looked correct — and a migration nobody can see finish is one that gets deleted as
    // "done" while the records it was meant to fix are all still out there.
    if (!this->isAddressPinned) {
        for (NvAddress* slot : { &this->localAddress, &this->remoteAddress, &this->ipv6Address }) {
            if (slot->isTailscaleRange()) {
                if (this->tailscaleAddress.isNull()) {
                    this->tailscaleAddress = *slot;
                }
                *slot = NvAddress();
                this->migratedOnLoad = true;
            }
            else if (slot->isLoopback()) {
                *slot = NvAddress();
                this->migratedOnLoad = true;
            }
        }
    }

    int appCount = settings.beginReadArray(SER_APPLIST);
    this->appList.reserve(appCount);
    for (int i = 0; i < appCount; i++) {
        settings.setArrayIndex(i);

        NvApp app(settings);
        this->appList.append(app);
    }
    settings.endArray();
    sortAppList();

    this->currentGameId = 0;
    this->pairState = PS_UNKNOWN;
    this->state = CS_UNKNOWN;
    this->gfeVersion = nullptr;
    this->appVersion = nullptr;
    this->maxLumaPixelsHEVC = 0;
    this->serverCodecModeSupport = 0;
    this->gpuModel = nullptr;
    this->isSupportedServerVersion = true;
    this->externalPort = this->remoteAddress.port();
    this->activeHttpsPort = 0;
}

void NvComputer::setRemoteAddress(QHostAddress address)
{
    QWriteLocker lock(&this->lock);

    Q_ASSERT(this->externalPort != 0);

    this->remoteAddress = NvAddress(address, this->externalPort);
}

void NvComputer::serialize(QSettings& settings, bool serializeApps) const
{
    QReadLocker lock(&this->lock);

    settings.setValue(SER_NAME, name);
    settings.setValue(SER_CUSTOMNAME, hasCustomName);
    settings.setValue(SER_UUID, uuid);
    settings.setValue(SER_SERVERID, serverId);
    settings.setValue(SER_MAC, macAddress);
    if (virtualDisplayKnown) {
        settings.setValue(SER_PD_VDCAPABLE, virtualDisplayCapable);
        settings.setValue(SER_PD_VDREASON, virtualDisplayUnavailable);
        settings.setValue(SER_PD_VDDETAIL, virtualDisplayUnavailableDetail);
    }
    if (!wakeMacAddress.isEmpty()) {
        settings.setValue(SER_WAKEMAC, wakeMacAddress);
    }
    else {
        settings.remove(SER_WAKEMAC);
    }
    {
        // Remember every address this host has been reached at (see seenAddresses).
        const NvAddress known[] = { activeAddress, localAddress, manualAddress, tailscaleAddress };
        for (const NvAddress& a : known) {
            if (a.isNull()) continue;
            const QString s = a.address() + ":" + QString::number(a.port());
            if (!seenAddresses.contains(s)) seenAddresses.append(s);
        }
        while (seenAddresses.size() > 8) seenAddresses.removeFirst();
    }
    settings.setValue(SER_PD_SEEN, seenAddresses);
    if (!preferredAddress.isNull()) {
        settings.setValue(SER_PD_PREFADDR, preferredAddress.address());
        settings.setValue(SER_PD_PREFPORT, preferredAddress.port());
    }
    else {
        settings.remove(SER_PD_PREFADDR);
        settings.remove(SER_PD_PREFPORT);
    }
    settings.setValue(SER_LOCALADDR, localAddress.address());
    settings.setValue(SER_LOCALPORT, localAddress.port());
    settings.setValue(SER_REMOTEADDR, remoteAddress.address());
    settings.setValue(SER_REMOTEPORT, remoteAddress.port());
    settings.setValue(SER_IPV6ADDR, ipv6Address.address());
    settings.setValue(SER_IPV6PORT, ipv6Address.port());
    settings.setValue(SER_MANUALADDR, manualAddress.address());
    settings.setValue(SER_MANUALPORT, manualAddress.port());
    settings.setValue(SER_TAILSCALEADDR, tailscaleAddress.address());
    settings.setValue(SER_TAILSCALEPORT, tailscaleAddress.port());
    settings.setValue(SER_SRVCERT, serverCert.toPem());
    settings.setValue(SER_NVIDIASOFTWARE, isNvidiaServerSoftware);
    settings.setValue(SER_ALIASSUFFIX, aliasSuffix);
    settings.setValue(SER_ADDRESSPINNED, isAddressPinned);
    settings.setValue(SER_STAGEIMAGE, stageImagePath);
    if (stageImageLightSet) {
        settings.setValue(SER_STAGEIMAGE_LIGHT, stageImagePathLight);
    }
    else {
        settings.remove(SER_STAGEIMAGE_LIGHT);
    }
    settings.remove(SER_STAGEPICOPACITY_OLD);
    settings.remove(SER_STAGESEED_OLD);
    settings.remove(SER_STAGEFROM_OLD);
    settings.remove(SER_STAGETO_OLD);
    settings.setValue(SER_STAGEOPACITY, stageOpacity);
    settings.remove(SER_STENABLED_OLD);
    settings.setValue(SER_HELDASLEEP, heldAsleep);

    // Avoid deleting an existing applist if we couldn't get one
    if (!appList.isEmpty() && serializeApps) {
        settings.remove(SER_APPLIST);
        settings.beginWriteArray(SER_APPLIST);
        for (int i = 0; i < appList.count(); i++) {
            settings.setArrayIndex(i);
            appList.at(i).serialize(settings);
        }
        settings.endArray();
    }
}

bool NvComputer::isEqualSerialized(const NvComputer &that) const
{
    return this->name == that.name &&
           this->hasCustomName == that.hasCustomName &&
           this->uuid == that.uuid &&
           this->serverId == that.serverId &&
           this->macAddress == that.macAddress &&
           this->wakeMacAddress == that.wakeMacAddress &&
           this->localAddress == that.localAddress &&
           this->remoteAddress == that.remoteAddress &&
           this->ipv6Address == that.ipv6Address &&
           this->manualAddress == that.manualAddress &&
           this->tailscaleAddress == that.tailscaleAddress &&
           this->serverCert == that.serverCert &&
           this->isNvidiaServerSoftware == that.isNvidiaServerSoftware &&
           this->aliasSuffix == that.aliasSuffix &&
           this->isAddressPinned == that.isAddressPinned &&
           this->stageImagePath == that.stageImagePath &&
           this->stageImagePathLight == that.stageImagePathLight &&
           this->stageImageLightSet == that.stageImageLightSet &&
           this->stageOpacity == that.stageOpacity &&
           this->heldAsleep == that.heldAsleep &&
           this->appList == that.appList;
}

void NvComputer::sortAppList()
{
    // ⚠️ appSortOrder() lives in nvapp.h because AppModel::updateAppList() inserts against
    // the same order and asserts that the two agree. Change one and the other must follow —
    // which is precisely why it is no longer written out twice.
    //
    // Read once for the whole sort rather than per comparison: the pins come off disk, and a
    // comparator is called O(n log n) times.
    const QSet<QString> pinned = PlaytimeManager::get()->pinnedOn(uuid);

    std::stable_sort(appList.begin(), appList.end(), [&pinned](const NvApp& a, const NvApp& b) {
        int oa = appSortOrder(a.name, pinned), ob = appSortOrder(b.name, pinned);
        if (oa != ob) return oa < ob;
        return a.name.toLower() < b.name.toLower();
    });
}

NvComputer::NvComputer(NvHTTP& http, QString serverInfo)
{
    this->serverCert = http.serverCert();

    this->hasCustomName = false;
    this->name = NvHTTP::getXmlString(serverInfo, "hostname");
    if (this->name.isEmpty()) {
        this->name = "UNKNOWN";
    }

    this->legacyUniqueId = NvHTTP::getXmlString(serverInfo, "uniqueid");
    QString newMacString = NvHTTP::getXmlString(serverInfo, "mac");
    QStringList macOctets = newMacString.split(':');
    if (macOctets.size() == 6) {
        QByteArray parsedMac;
        parsedMac.reserve(6);
        bool validMac = true;
        for (const QString& macOctet : std::as_const(macOctets)) {
            bool ok = false;
            int octet = macOctet.toInt(&ok, 16);
            if (!ok || octet < 0 || octet > 0xFF) {
                validMac = false;
                break;
            }
            parsedMac.append((char)octet);
        }
        if (validMac && parsedMac != QByteArray(6, '\0')) {
            this->macAddress = parsedMac;
        }
    }

    QString codecSupport = NvHTTP::getXmlString(serverInfo, "ServerCodecModeSupport");
    if (!codecSupport.isEmpty()) {
        this->serverCodecModeSupport = codecSupport.toInt();
    }
    else {
        // Assume H.264 is always supported
        this->serverCodecModeSupport = SCM_H264;
    }
    // Listed only when it differs from ServerCodecModeSupport; absent is 0.
    this->desktopCodecModeSupport = NvHTTP::getXmlString(serverInfo, "PdDesktopCodecModeSupport").toInt();

    bool validLink = false;
    const auto hostLink = NvHTTP::getXmlString(serverInfo, "PyroWaveHostLinkMbps").toUInt(&validLink);
    this->pyrowaveHostLinkMbps = validLink && hostLink <= 400000 ? hostLink : 0;
    // PyroWave Test (7.0.0): Vibeshine/Vibepollo 2.0.1 announce their paired UDP probe here.
    this->pointerFlat = NvHTTP::getXmlString(serverInfo, "PhaseDeskPointerFlat") == "1";
    this->hostAppVersion = NvHTTP::getXmlString(serverInfo, "PhaseDeskHostVersion");
    this->pdHosts = NvHTTP::getXmlString(serverInfo, "PdHosts");
    this->runningDisplay = NvHTTP::getXmlString(serverInfo, "PdRunningDisplay");
    {
        static const QRegularExpression plain(QStringLiteral("^[0-9]+(\\.[0-9]+){1,3}$"));
        const QString hostUpdate = NvHTTP::getXmlString(serverInfo, "PhaseDeskHostUpdate");
        this->hostAppUpdate = plain.match(hostUpdate).hasMatch() ? hostUpdate : QString();
    }
    {
        const QString capable = NvHTTP::getXmlString(serverInfo, "VirtualDisplayCapable");
        this->virtualDisplayCapable = capable == QLatin1String("1") || capable.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
        this->virtualDisplayKnown = !capable.isEmpty();
        this->virtualDisplayUnavailable = NvHTTP::getXmlString(serverInfo, "VirtualDisplayUnavailableReason");
        // Shown to people: keep it to what a kernel release looks like.
        static const QRegularExpression release(QStringLiteral("^[A-Za-z0-9._+-]{1,64}$"));
        const QString detail = NvHTTP::getXmlString(serverInfo, "VirtualDisplayUnavailableDetail");
        this->virtualDisplayUnavailableDetail = release.match(detail).hasMatch() ? detail : QString();
    }
    this->pyrowaveTestable = NvHTTP::getXmlString(serverInfo, "PyroWaveUdpProbeVersion") == "1" &&
                             NvHTTP::getXmlString(serverInfo, "PyroWaveUdpProbeBurstVersion") == "1";

    QString maxLumaPixelsHEVC = NvHTTP::getXmlString(serverInfo, "MaxLumaPixelsHEVC");
    if (!maxLumaPixelsHEVC.isEmpty()) {
        this->maxLumaPixelsHEVC = maxLumaPixelsHEVC.toInt();
    }
    else {
        this->maxLumaPixelsHEVC = 0;
    }

    this->displayModes = NvHTTP::getDisplayModeList(serverInfo);
    std::stable_sort(this->displayModes.begin(), this->displayModes.end(),
                     [](const NvDisplayMode& mode1, const NvDisplayMode& mode2) {
        return (uint64_t)mode1.width * mode1.height * mode1.refreshRate <
                (uint64_t)mode2.width * mode2.height * mode2.refreshRate;
    });

    // We can get an IPv4 loopback address if we're using the GS IPv6 Forwarder
    this->localAddress = NvAddress(NvHTTP::getXmlString(serverInfo, "LocalIP"), http.httpPort());
    // Reached over loopback — which happens whenever StreamLight runs on the machine that is
    // also the host — the server reports 127.0.0.1 as its LocalIP, the same way it reports
    // its Tailscale IP when reached over Tailscale. Was a `startsWith("127.")` string test,
    // which is blind to ::1.
    if (this->localAddress.isLoopback()) {
        this->localAddress = NvAddress();
    }

    // When the host is reached over Tailscale it reports its Tailscale-interface IP
    // as LocalIP. Letting that land in localAddress poisons route selection: the 100.x
    // endpoint answers from everywhere (including back on the LAN), so the poller would
    // pin to it and never fall back to the real LAN. Route it to the Tailscale slot
    // (kept as a last-resort fallback) instead and leave the LAN slot empty.
    if (this->localAddress.isTailscaleRange()) {
        this->tailscaleAddress = this->localAddress;
        this->localAddress = NvAddress();
    }

    QString httpsPort = NvHTTP::getXmlString(serverInfo, "HttpsPort");
    if (httpsPort.isEmpty() || (this->activeHttpsPort = httpsPort.toUShort()) == 0) {
        this->activeHttpsPort = DEFAULT_HTTPS_PORT;
    }

    // This is an extension which is not present in GFE. It is present for Sunshine to be able
    // to support dynamic HTTP WAN ports without requiring the user to manually enter the port.
    QString remotePortStr = NvHTTP::getXmlString(serverInfo, "ExternalPort");
    if (remotePortStr.isEmpty() || (this->externalPort = remotePortStr.toUShort()) == 0) {
        this->externalPort = http.httpPort();
    }

    QString remoteAddress = NvHTTP::getXmlString(serverInfo, "ExternalIP");
    if (!remoteAddress.isEmpty()) {
        this->remoteAddress = NvAddress(remoteAddress, this->externalPort);
    }
    else {
        this->remoteAddress = NvAddress();
    }

    // Defensively keep a Tailscale-range address out of the remote slot too (same
    // reasoning as LocalIP above), funnelling it into the Tailscale fallback.
    if (this->remoteAddress.isTailscaleRange()) {
        if (this->tailscaleAddress.isNull()) {
            this->tailscaleAddress = this->remoteAddress;
        }
        this->remoteAddress = NvAddress();
    }

    // Phase Desk Host 0.1.11 and later report the computer's private addresses on all its networks
    // (PdAddresses: home network, ZeroTier, Tailscale ...). They are kept with the addresses this
    // computer was seen at, so it is found on a network it never answered on from here, without
    // anybody typing an address. Only plain private IPv4 addresses are taken from a host.
    {
        const QStringList reported = NvHTTP::getXmlString(serverInfo, "PdAddresses").split(',', Qt::SkipEmptyParts);
        int taken = 0;
        for (const QString& part : reported) {
            const QString text = part.trimmed();
            QHostAddress a;
            if (!a.setAddress(text) || a.protocol() != QAbstractSocket::IPv4Protocol) continue;
            if (!PdNetwork::isPrivateV4(a) || a.isInSubnet(QHostAddress("169.254.0.0"), 16)) continue;
            const NvAddress addr(a.toString(), http.httpPort());
            const QString s = addr.address() + ":" + QString::number(addr.port());
            if (!this->seenAddresses.contains(s)) this->seenAddresses.append(s);
            if (addr.isTailscaleRange() && this->tailscaleAddress.isNull()) this->tailscaleAddress = addr;
            if (++taken >= 6) break;
        }
    }

    // Real Nvidia host software (GeForce Experience and RTX Experience) both use the 'Mjolnir'
    // codename in the state field and no version of Sunshine does. We can use this to bypass
    // some assumptions about Nvidia hardware that don't apply to Sunshine hosts.
    this->isNvidiaServerSoftware = NvHTTP::getXmlString(serverInfo, "state").contains("MJOLNIR");

    this->pairState = NvHTTP::getXmlString(serverInfo, "PairStatus") == "1" ?
                PS_PAIRED : PS_NOT_PAIRED;
    this->currentGameId = NvHTTP::getCurrentGame(serverInfo);
    this->appVersion = NvHTTP::getXmlString(serverInfo, "appversion");
    this->gfeVersion = NvHTTP::getXmlString(serverInfo, "GfeVersion");
    this->gpuModel = NvHTTP::getXmlString(serverInfo, "gputype");
    this->activeAddress = http.address();
    this->state = NvComputer::CS_ONLINE;
    this->isSupportedServerVersion = CompatFetcher::isGfeVersionSupported(this->gfeVersion);
}

bool NvComputer::wake() const
{
    // One payload per MAC: the one the host reports and, since 8.1.0, the one the user added
    // for another card of the same PC (wakeMacAddress, issue #45). Both are sent everywhere.
    QList<QByteArray> wolPayloads;

    {
        QReadLocker readLocker(&lock);

        if (state == NvComputer::CS_ONLINE) {
            qWarning() << name << "is already online";
            return true;
        }

        QList<QByteArray> macs;
        if (macAddress.size() == 6) {
            macs.append(macAddress);
        }
        if (wakeMacAddress.size() == 6 && wakeMacAddress != macAddress) {
            macs.append(wakeMacAddress);
        }

        if (macs.isEmpty()) {
            qWarning() << name << "has no valid MAC address stored";
            return false;
        }

        // Create the WoL payloads
        for (const QByteArray& mac : std::as_const(macs)) {
            QByteArray wolPayload;
            wolPayload.append(QByteArray::fromHex("FFFFFFFFFFFF"));
            for (int i = 0; i < 16; i++) {
                wolPayload.append(mac);
            }
            Q_ASSERT(wolPayload.size() == 102);
            wolPayloads.append(wolPayload);
            qInfo().noquote() << "WoL for" << name << "to" << QString(mac.toHex(':'));
        }
    }

    // Ports used as-is
    const quint16 STATIC_WOL_PORTS[] = {
        9, // Standard WOL port (privileged port)
        47009, // Port opened by Moonlight Internet Hosting Tool for WoL (non-privileged port)
    };

    // Ports offset by the HTTP base port for hosts using alternate ports
    const quint16 DYNAMIC_WOL_PORTS[] = {
        47998, 47999, 48000, 48002, 48010, // Ports opened by GFE
    };

    // Add the addresses that we know this host to be
    // and broadcast addresses for this link just in
    // case the host has timed out in ARP entries.
    QMap<QString, quint16> addressMap;
    QSet<quint16> basePortSet;
    const auto uniqueHostAddresses = uniqueAddresses();
    for (const NvAddress& addr : uniqueHostAddresses) {
        addressMap.insert(addr.address(), addr.port());
        basePortSet.insert(addr.port());
    }
    addressMap.insert("255.255.255.255", 0);

    // Try to broadcast on all available NICs
    const auto allInterfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& nic : allInterfaces) {
        // Ensure the interface is up and skip the loopback adapter
        if ((nic.flags() & QNetworkInterface::IsUp) == 0 ||
                (nic.flags() & QNetworkInterface::IsLoopBack) != 0) {
            continue;
        }

        QHostAddress allNodesMulticast("FF02::1");
        const auto allInterfaceAddresses = nic.addressEntries();
        for (const QNetworkAddressEntry& addr : allInterfaceAddresses) {
            // Store the scope ID for this NIC if IPv6 is enabled
            if (!addr.ip().scopeId().isEmpty()) {
                allNodesMulticast.setScopeId(addr.ip().scopeId());
            }

            // Skip IPv6 which doesn't support broadcast
            if (!addr.broadcast().isNull()) {
                addressMap.insert(addr.broadcast().toString(), 0);
            }
        }

        if (!allNodesMulticast.scopeId().isEmpty()) {
            addressMap.insert(allNodesMulticast.toString(), 0);
        }
    }

    // Try all unique address strings or host names
    bool success = false;
    for (auto i = addressMap.constBegin(); i != addressMap.constEnd(); i++) {
        QHostAddress literalAddress;
        QList<QHostAddress> addressList;

        // If this is an IPv4/IPv6 literal, don't use QHostInfo::fromName() because that will
        // try to perform a reverse DNS lookup that leads to delays sending WoL packets.
        if (literalAddress.setAddress(i.key())) {
            addressList.append(literalAddress);
        }
        else {
            QHostInfo hostInfo = QHostInfo::fromName(i.key());
            if (hostInfo.error() != QHostInfo::NoError) {
                qWarning() << "Error resolving" << i.key() << ":" << hostInfo.errorString();
                continue;
            }

            addressList.append(hostInfo.addresses());
        }

        // Try all IP addresses that this string resolves to
        for (QHostAddress& address : addressList) {
            QUdpSocket sock;

            // Send to all static ports
            for (quint16 port : STATIC_WOL_PORTS) {
                for (const QByteArray& wolPayload : std::as_const(wolPayloads)) {
                    if (sock.writeDatagram(wolPayload, address, port) == wolPayload.size()) {
                        qInfo().nospace().noquote() << "Sent WoL packet to " << name << " via " << address.toString() << ":" << port;
                        success = true;
                    }
                    else {
                        qWarning() << "Send failed:" << sock.error();
                    }
                }
            }

            QList<quint16> basePorts;
            if (i.value() != 0) {
                // If we have a known base port for this address, use only that port
                basePorts.append(i.value());
            }
            else {
                // If this is a broadcast address without a known HTTP port, try all of them
                basePorts.append(basePortSet.values());
            }

            // Send to all dynamic ports using the HTTP port offset(s) for this address
            for (quint16 basePort : basePorts) {
                for (quint16 port : DYNAMIC_WOL_PORTS) {
                    port = (port - 47989) + basePort;

                    for (const QByteArray& wolPayload : std::as_const(wolPayloads)) {
                        if (sock.writeDatagram(wolPayload, address, port) == wolPayload.size()) {
                            qInfo().nospace().noquote() << "Sent WoL packet to " << name << " via " << address.toString() << ":" << port;
                            success = true;
                        }
                        else {
                            qWarning() << "Send failed:" << sock.error();
                        }
                    }
                }
            }
        }
    }

    return success;
}

NvComputer::ReachabilityType NvComputer::getActiveAddressReachability() const
{
    NvAddress copyOfActiveAddress;

    {
        QReadLocker readLocker(&lock);

        if (activeAddress.isNull()) {
            return ReachabilityType::RI_UNKNOWN;
        }

        // Grab a copy of the active address to avoid having to hold
        // the computer lock while doing socket operations
        copyOfActiveAddress = activeAddress;
    }

    QTcpSocket s;
    s.setProxy(QNetworkProxy::NoProxy);
    s.connectToHost(copyOfActiveAddress.address(), copyOfActiveAddress.port());
    if (s.waitForConnected(3000)) {
        Q_ASSERT(!s.localAddress().isNull());
        Q_ASSERT(!s.peerAddress().isNull());

        const auto allInterfaces = QNetworkInterface::allInterfaces();
        for (const QNetworkInterface& nic : allInterfaces) {
            // Ensure the interface is up
            if ((nic.flags() & QNetworkInterface::IsUp) == 0) {
                continue;
            }

            const auto allInterfaceAddresses = nic.addressEntries();
            for (const QNetworkAddressEntry& addr : allInterfaceAddresses) {
                if (addr.ip() == s.localAddress()) {
                    qInfo() << "Found matching interface:" << nic.humanReadableName() << nic.hardwareAddress() << nic.flags();

#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
                    qInfo() << "Interface Type:" << nic.type();
                    qInfo() << "Interface MTU:" << nic.maximumTransmissionUnit();

                    if (nic.type() == QNetworkInterface::Virtual ||
                            nic.type() == QNetworkInterface::Ppp) {
                        // Treat PPP and virtual interfaces as likely VPNs
                        return ReachabilityType::RI_VPN;
                    }

                    if (nic.maximumTransmissionUnit() != 0 && nic.maximumTransmissionUnit() < 1500) {
                        // Treat MTUs under 1500 as likely VPNs
                        return ReachabilityType::RI_VPN;
                    }
#endif

                    if (nic.flags() & QNetworkInterface::IsPointToPoint) {
                        // Treat point-to-point links as likely VPNs.
                        // This check detects OpenVPN on Unix-like OSes.
                        return ReachabilityType::RI_VPN;
                    }

#ifdef Q_OS_WINDOWS
                    if (nic.name().startsWith("iftype53_") || nic.name().startsWith("iftype131_")) {
                        // Match by NDIS interface type. These values are Microsoft's recommended values for VPN connections:
                        // https://learn.microsoft.com/en-US/troubleshoot/windows-client/networking/windows-connection-manager-disconnects-wlan#more-information
                        //
                        // The following VPNs use IF_TYPE_PROP_VIRTUAL under Windows:
                        //  - WireguardNT VPNs
                        //  - All WinTun-based VPNs (such as Slack Nebula)
                        //  - OpenVPN with tap-windows6
                        return ReachabilityType::RI_VPN;
                    }
#endif

                    if (nic.hardwareAddress().startsWith("00:FF", Qt::CaseInsensitive)) {
                        // OpenVPN TAP interfaces have a MAC address starting with 00:FF on Windows
                        return ReachabilityType::RI_VPN;
                    }

                    if (nic.humanReadableName().startsWith("ZeroTier")) {
                        // ZeroTier interfaces always start with "ZeroTier"
                        return ReachabilityType::RI_VPN;
                    }

                    if (nic.humanReadableName().contains("VPN")) {
                        // This one is just a final VPN heuristic if all else fails
                        return ReachabilityType::RI_VPN;
                    }

                    // Didn't meet any of our VPN heuristics. Let's see if the peer address is on-link.
                    Q_ASSERT(addr.prefixLength() >= 0);
                    if (addr.prefixLength() >= 0 && s.localAddress().isInSubnet(s.peerAddress(), addr.prefixLength())) {
                        return ReachabilityType::RI_LAN;
                    }

                    // Default to unknown if nothing else matched
                    return ReachabilityType::RI_UNKNOWN;
                }
            }
        }

        qWarning() << "No match found for address:" << s.localAddress();
        return ReachabilityType::RI_UNKNOWN;
    }
    else {
        // If we fail to connect, just pretend that it's not a VPN
        qWarning() << "Unable to check for reachability within 3 seconds";
        return ReachabilityType::RI_UNKNOWN;
    }
}

bool NvComputer::updateAppList(QVector<NvApp> newAppList) {
    // Propagate client-side attributes to the new app list
    for (const NvApp& existingApp : std::as_const(appList)) {
        for (NvApp& newApp : newAppList) {
            if (existingApp.id == newApp.id) {
                newApp.hidden = existingApp.hidden;
                newApp.directLaunch = existingApp.directLaunch;
            }
        }
    }

    std::stable_sort(newAppList.begin(), newAppList.end(), [](const NvApp& app1, const NvApp& app2) {
        return app1.name.toLower() < app2.name.toLower();
    });

    if (appList == newAppList) {
        return false;
    }

    appList = newAppList;
    return true;
}

QString NvComputer::storageKey() const
{
    QReadLocker readLocker(&lock);
    return aliasSuffix.isEmpty() ? uuid : (uuid + QStringLiteral("#") + aliasSuffix);
}

QVector<NvAddress> NvComputer::uniqueAddresses() const
{
    QReadLocker readLocker(&lock);
    QVector<NvAddress> uniqueAddressList;

    // Pinned hosts (e.g. Tailscale clones) reach the PC only through their
    // manualAddress. Skipping the other endpoints prevents the poller from
    // ever falling back to a LAN/remote address that belongs to the parent
    // tile, which would silently merge the two.
    if (isAddressPinned && !manualAddress.isNull()) {
        uniqueAddressList.append(manualAddress);
        Q_ASSERT(!uniqueAddressList.isEmpty());
        return uniqueAddressList;
    }

    // A CA-trusted host is verified by its DNS name: that address (manualAddress) is tried
    // ahead of the IP literals.
    if (isCaTrustedIdentity() && !manualAddress.isNull()) {
        uniqueAddressList.append(manualAddress);
    }

    // When the host's "Tailscale" option is chosen, force the 100.x endpoint to the
    // front so the poller pins the active connection to Tailscale even on the LAN.
    if (preferTailscaleAddress && !tailscaleAddress.isNull()) {
        uniqueAddressList.append(tailscaleAddress);
    }

    // Phase Desk: the order the poller tries this host's addresses in. The first that
    // answers is used, so this order is the whole route choice:
    //   1. the network picked under "Connect Using" for this run, else the default one;
    //   2. every address on this computer's local network (a real Ethernet or Wi-Fi card);
    //   3. the rest: the address in use, the host-reported and typed ones, Tailscale,
    //      ZeroTier and any other network the host was reached on.
    // The host's public internet address is never tried unless the user typed it in: it
    // only works with port forwarding, and inside the home it is a detour at best.
    // The order is the same on every poll, so being on the local network always wins and
    // nothing "fights": another network is used only when the local one does not answer,
    // or when the user chose it.
    if (!sessionAddress.isNull()) {
        uniqueAddressList.append(sessionAddress);
    }
    else if (!sessionAuto && !preferredAddress.isNull()) {
        uniqueAddressList.append(preferredAddress);
    }

    QVector<NvAddress> known;
    known.append(activeAddress);
    known.append(localAddress);
    known.append(ipv6Address);
    known.append(manualAddress);
    known.append(tailscaleAddress);
    for (const QString& s : std::as_const(seenAddresses)) {
        const int colon = s.lastIndexOf(':');
        if (colon <= 0) continue;
        known.append(NvAddress(s.left(colon), s.mid(colon + 1).toUInt()));
    }
    known.append(remoteAddress);

    for (const NvAddress& a : std::as_const(known)) {
        if (a.isNull()) continue;
        const auto kind = PdNetwork::classify(a.address());
        if (kind == PdNetwork::Local || kind == PdNetwork::IPv6) uniqueAddressList.append(a);
    }
    // The host's network cards, as this computer's neighbour table sees them on the local
    // network: finds the local address of a host that was only ever reached another way.
    {
        const quint16 port = !activeAddress.isNull() ? activeAddress.port() : DEFAULT_HTTP_PORT;
        for (const QByteArray& mac : { macAddress, wakeMacAddress }) {
            for (const QString& ip : PdNetwork::neighbourAddresses(mac)) {
                uniqueAddressList.append(NvAddress(ip, port));
            }
        }
    }
    for (const NvAddress& a : std::as_const(known)) {
        if (a.isNull()) continue;
        if (PdNetwork::classify(a.address()) == PdNetwork::Public && !(a == manualAddress)) continue;
        uniqueAddressList.append(a);
    }

    // Prune duplicates (always giving precedence to the first)
    for (int i = 0; i < uniqueAddressList.count(); i++) {
        if (uniqueAddressList[i].isNull()) {
            uniqueAddressList.remove(i);
            i--;
            continue;
        }
        for (int j = i + 1; j < uniqueAddressList.count(); j++) {
            if (uniqueAddressList[i] == uniqueAddressList[j]) {
                // Always remove the later occurrence
                uniqueAddressList.remove(j);
                j--;
            }
        }
    }

    // A host known only by its public address (nothing else ever answered): keep it, so
    // the list is never empty.
    if (uniqueAddressList.isEmpty() && !remoteAddress.isNull()) {
        uniqueAddressList.append(remoteAddress);
    }

    return uniqueAddressList;
}

bool NvComputer::update(const NvComputer& that)
{
    bool changed = false;

    // Lock us for write and them for read
    QWriteLocker thisLock(&this->lock);
    QReadLocker thatLock(&that.lock);

    // Server identity may not change once established
    Q_ASSERT(this->serverId.isEmpty() || that.serverId.isEmpty() || this->serverId == that.serverId);

#define ASSIGN_IF_CHANGED(field)       \
    if (this->field != that.field) {   \
        this->field = that.field;      \
        changed = true;                \
    }

#define ASSIGN_IF_CHANGED_AND_NONEMPTY(field) \
    if (!that.field.isEmpty() &&              \
        this->field != that.field) {          \
        this->field = that.field;             \
        changed = true;                       \
    }

#define ASSIGN_IF_CHANGED_AND_NONNULL(field)  \
    if (!that.field.isNull() &&               \
        this->field != that.field) {          \
        this->field = that.field;             \
        changed = true;                       \
    }

    if (!hasCustomName) {
        // Only overwrite the name if it's not custom
        ASSIGN_IF_CHANGED(name);
    }
    ASSIGN_IF_CHANGED_AND_NONEMPTY(serverId);
    ASSIGN_IF_CHANGED_AND_NONEMPTY(macAddress);
    // Don't let a Tailscale-routed poll overwrite the LAN endpoints: when reached
    // over Tailscale the host reports its Tailscale-interface IP as LocalIP, which
    // would collapse localAddress onto the 100.x address (both IP lines identical,
    // and the active connection stuck on Tailscale even back on the LAN). Keep the
    // LAN-discovered values in that case. (Same idea as the old isAddressPinned clone.)
    bool viaTailscale = !this->tailscaleAddress.isNull()
                        && that.activeAddress == this->tailscaleAddress;
    if (!this->isAddressPinned && !viaTailscale) {
        // Phase Desk: the host reports as its "local" address the one it was reached on.
        // Reached over ZeroTier, that is the ZeroTier address. A local-network address
        // already on record is never replaced by one that is not on this computer's
        // local network.
        const bool keepLocal = !this->localAddress.isNull() && !that.localAddress.isNull() &&
                               PdNetwork::classify(this->localAddress.address()) == PdNetwork::Local &&
                               PdNetwork::classify(that.localAddress.address()) != PdNetwork::Local;
        if (!keepLocal) {
            ASSIGN_IF_CHANGED_AND_NONNULL(localAddress);
        }
        ASSIGN_IF_CHANGED_AND_NONNULL(remoteAddress);
        ASSIGN_IF_CHANGED_AND_NONNULL(ipv6Address);
    }
    // Adopt a Tailscale endpoint discovered from the host's reported addresses
    // (classified in the serverinfo constructor), but never clobber one already known.
    if (this->tailscaleAddress.isNull() && !that.tailscaleAddress.isNull()) {
        this->tailscaleAddress = that.tailscaleAddress;
        changed = true;
    }
    ASSIGN_IF_CHANGED_AND_NONNULL(manualAddress);
    // Phase Desk: addresses learned anywhere are added, never dropped here.
    for (const QString& s : std::as_const(that.seenAddresses)) {
        if (!this->seenAddresses.contains(s)) {
            this->seenAddresses.append(s);
            changed = true;
        }
    }
    ASSIGN_IF_CHANGED(activeHttpsPort);
    ASSIGN_IF_CHANGED(externalPort);
    ASSIGN_IF_CHANGED(pairState);
    ASSIGN_IF_CHANGED(serverCodecModeSupport);
    ASSIGN_IF_CHANGED(desktopCodecModeSupport);
    ASSIGN_IF_CHANGED(pyrowaveHostLinkMbps);
    ASSIGN_IF_CHANGED(pyrowaveTestable);
    ASSIGN_IF_CHANGED(pointerFlat);
    ASSIGN_IF_CHANGED(hostAppVersion);
    // Only a paired (HTTPS) answer carries the list: a plain one must not wipe it.
    ASSIGN_IF_CHANGED_AND_NONEMPTY(pdHosts);
    ASSIGN_IF_CHANGED(hostAppUpdate);
    ASSIGN_IF_CHANGED(virtualDisplayCapable);
    ASSIGN_IF_CHANGED(virtualDisplayKnown);
    ASSIGN_IF_CHANGED(virtualDisplayUnavailable);
    ASSIGN_IF_CHANGED(virtualDisplayUnavailableDetail);
    ASSIGN_IF_CHANGED(currentGameId);
    ASSIGN_IF_CHANGED(runningDisplay);
    // Phase Desk: an update found by some other route (an mDNS answer, a host-reported
    // address) never moves a computer off the network it is on when that network is the
    // one chosen under Connect Using, or — with no choice made — the local network.
    {
        const NvAddress chosen = !this->sessionAddress.isNull() ? this->sessionAddress
                               : (!this->sessionAuto ? this->preferredAddress : NvAddress());
        bool keep = false;
        if (this->state == CS_ONLINE && !this->activeAddress.isNull() && !that.activeAddress.isNull()) {
            if (!chosen.isNull()) {
                keep = this->activeAddress == chosen && !(that.activeAddress == chosen);
            }
            else {
                keep = PdNetwork::classify(this->activeAddress.address()) == PdNetwork::Local &&
                       PdNetwork::classify(that.activeAddress.address()) != PdNetwork::Local;
            }
        }
        if (!keep) {
            ASSIGN_IF_CHANGED(activeAddress);
        }
    }
    ASSIGN_IF_CHANGED(state);
    ASSIGN_IF_CHANGED(gfeVersion);
    ASSIGN_IF_CHANGED(appVersion);
    ASSIGN_IF_CHANGED(isSupportedServerVersion);
    ASSIGN_IF_CHANGED(isNvidiaServerSoftware);
    ASSIGN_IF_CHANGED(maxLumaPixelsHEVC);
    ASSIGN_IF_CHANGED(gpuModel);
    if (this->isCaTrustedIdentity()) {
        if (!this->serverCert.isNull()) {
            this->serverCert = QSslCertificate();
            changed = true;
        }
    }
    else {
        ASSIGN_IF_CHANGED_AND_NONNULL(serverCert);
    }
    ASSIGN_IF_CHANGED_AND_NONEMPTY(displayModes);

    if (!that.appList.isEmpty()) {
        // updateAppList() handles merging client-side attributes
        updateAppList(that.appList);
    }

    return changed;
}

bool NvComputer::isThisComputer() const
{
    if (PdNetwork::isOwnMac(macAddress) || PdNetwork::isOwnMac(wakeMacAddress)) return true;
    // It answers on an address this computer has: there is nobody else there.
    if (!activeAddress.isNull() && PdNetwork::isOwnHost(activeAddress.address())) return true;

    // The public internet address is left out on purpose: every computer behind the same
    // router shares it.
    bool sameAddress = false;
    for (const NvAddress* a : { &localAddress, &manualAddress, &ipv6Address }) {
        if (!a->isNull() && PdNetwork::isOwnHost(a->address())) sameAddress = true;
    }
    for (const QString& s : seenAddresses) {
        if (PdNetwork::isOwnHost(s)) sameAddress = true;
    }
    if (!sameAddress) return false;

    // A saved address alone is no proof away from home: private addresses repeat from network
    // to network, so a laptop elsewhere can have been given the very one the computer has at
    // home, and that computer, reached over a VPN, was taken for this one and left out of the
    // list. Then the name decides.
    return PdNetwork::isOwnHost(name);
}
