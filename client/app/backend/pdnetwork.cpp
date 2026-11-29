#include "pdnetwork.h"

// Phase Desk: what kind of network card an adapter is, asked of the operating system itself
// rather than guessed from its name, so the answer is the same on every OS. Adapter names
// differ per OS (ZeroTier is "zt…" on Linux but "ethernet_32773" on Windows), so a name is
// only ever used where the OS itself fixes it.

#ifdef Q_OS_WIN32
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#endif

#include <QDir>
#include <QFileInfo>

namespace PdNetwork {

#ifdef Q_OS_WIN32

// Windows says what an adapter is: its driver's description ("ZeroTier Virtual Port",
// "Tailscale Tunnel") and whether it is a hardware network card. Hyper-V switches, WAN
// miniports and every VPN app's adapter (WireGuard, WinTun, OpenVPN TAP) are not hardware.
int adapterKind(const QNetworkInterface& nic)
{
    MIB_IF_ROW2 row = {};
    row.InterfaceIndex = static_cast<NET_IFINDEX>(nic.index());
    if (row.InterfaceIndex == 0 || GetIfEntry2(&row) != NO_ERROR) return Other;

    const QString desc = QString::fromWCharArray(row.Description);
    if (desc.contains(QLatin1String("ZeroTier"), Qt::CaseInsensitive)) return ZeroTier;
    if (desc.contains(QLatin1String("Tailscale"), Qt::CaseInsensitive)) return Tailscale;
    if (row.InterfaceAndOperStatusFlags.HardwareInterface &&
            (row.Type == IF_TYPE_ETHERNET_CSMACD || row.Type == IF_TYPE_IEEE80211)) {
        return Local;
    }
    return Other;
}

QList<QPair<QString, QByteArray>> neighbourTable()
{
    QList<QPair<QString, QByteArray>> out;
    PMIB_IPNET_TABLE2 table = nullptr;
    if (GetIpNetTable2(AF_INET, &table) != NO_ERROR || table == nullptr) return out;
    for (ULONG i = 0; i < table->NumEntries; i++) {
        const MIB_IPNET_ROW2& r = table->Table[i];
        if (r.PhysicalAddressLength != 6) continue;
        if (r.State == NlnsUnreachable || r.State == NlnsIncomplete) continue;
        const QByteArray hw(reinterpret_cast<const char*>(r.PhysicalAddress), 6);
        if (hw == QByteArray(6, '\0') || hw == QByteArray(6, '\xff')) continue;
        const QHostAddress ip(ntohl(r.Address.Ipv4.sin_addr.s_addr));
        out.append({ ip.toString(), hw });
    }
    FreeMibTable(table);
    return out;
}

#else

#ifdef Q_OS_LINUX
// A network card is hardware when the kernel ties it to a device (PCI, USB, SDIO…). A bridge,
// bond or VLAN counts when a card under it does, so a LAN bridged over a real card stays the
// local network; VPN tunnels, container and VM bridges have no device under them.
static bool isPhysical(const QString& name, int depth = 0)
{
    const QString base = QStringLiteral("/sys/class/net/") + name;
    if (QFileInfo::exists(base + QStringLiteral("/device"))) return true;
    if (depth >= 4) return false;
    const QStringList lowers = QDir(base).entryList({ QStringLiteral("lower_*") }, QDir::AllEntries | QDir::System);
    for (const QString& l : lowers) {
        if (isPhysical(l.mid(6), depth + 1)) return true;
    }
    return false;
}
#endif

int adapterKind(const QNetworkInterface& nic)
{
    const QString n = nic.name().toLower();
    // ZeroTier and Tailscale name their Linux and macOS devices themselves: zt<id> and
    // tailscale0 (feth/utun on macOS, where Tailscale is also known by its address range).
    if (n.startsWith(QLatin1String("zt"))) return ZeroTier;
    if (n.startsWith(QLatin1String("tailscale"))) return Tailscale;
    if (nic.type() != QNetworkInterface::Ethernet && nic.type() != QNetworkInterface::Wifi) return Other;
#ifdef Q_OS_LINUX
    return isPhysical(nic.name()) ? Local : Other;
#else
    return isVirtualName(n) ? Other : Local;
#endif
}

QList<QPair<QString, QByteArray>> neighbourTable()
{
    QList<QPair<QString, QByteArray>> out;
    QFile f(QStringLiteral("/proc/net/arp"));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
    f.readLine();   // header
    while (!f.atEnd()) {
        const QStringList cols = QString::fromLatin1(f.readLine()).simplified().split(' ');
        if (cols.size() < 4) continue;
        const QByteArray hw = QByteArray::fromHex(cols[3].toLatin1().replace(":", ""));
        if (hw.size() == 6 && hw != QByteArray(6, '\0')) out.append({ cols[0], hw });
    }
    return out;
}

#endif

}
