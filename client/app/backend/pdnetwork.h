#pragma once

// Phase Desk: which network an address of a host is on, seen from this computer.
//
//   Local     — on the subnet of one of this computer's hardware network cards (Ethernet or
//               Wi-Fi), as the OS reports it. A VPN app's virtual adapter, a Hyper-V or
//               container switch never counts, so a VPN is never taken for the local network.
//   ZeroTier  — on the subnet of a ZeroTier adapter (its driver on Windows, zt* elsewhere).
//   Tailscale — 100.64.0.0/10, Tailscale's IPv6 range, or a Tailscale adapter.
//
// What an adapter is comes from the OS (pdnetwork.cpp), never from a name another OS uses.
//   Other     — reachable through some other adapter, or a private address on no adapter.
//   Public    — a public internet address that is on none of this computer's networks:
//               the host's internet address as its router shows it. Never offered as a
//               choice and never tried, unless the user typed it in.
//
// The adapter list is read at most once a second.

#include <QHostAddress>
#include <QNetworkInterface>
#include <QElapsedTimer>
#include <QMutex>
#include <QList>
#include <QFile>
#include <QStringList>
#include <QSysInfo>

namespace PdNetwork {

enum Kind { Local = 0, ZeroTier, Tailscale, IPv6, Other, Public };

struct Nic { QHostAddress ip; int prefix; int kind; };

// pdnetwork.cpp, per OS: the Kind of one adapter, and this computer's neighbour (ARP) table.
int adapterKind(const QNetworkInterface& nic);
QList<QPair<QString, QByteArray>> neighbourTable();

// Adapters that VPN apps, containers and virtual machines create. Some of them present
// themselves as Ethernet (tap-mode VPNs, bridges), so the name is checked as well.
inline bool isVirtualName(const QString& n)
{
    static const char* const prefixes[] = {
        "tun", "tap", "wg", "ppp", "ipsec", "vpn", "proton", "pia", "nordlynx", "mullvad",
        "docker", "br-", "veth", "virbr", "vmnet", "vboxnet", "utun", "lxc", "podman", "cni"
    };
    for (const char* p : prefixes) {
        if (n.startsWith(QLatin1String(p))) return true;
    }
    return false;
}

inline QList<Nic> nics()
{
    static QMutex mutex;
    static QElapsedTimer age;
    static QList<Nic> cache;
    QMutexLocker lock(&mutex);
    if (age.isValid() && age.elapsed() < 1000) return cache;
    cache.clear();
    const auto all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& nic : all) {
        if ((nic.flags() & QNetworkInterface::IsUp) == 0 || (nic.flags() & QNetworkInterface::IsLoopBack) != 0) continue;
        const int kind = adapterKind(nic);
        for (const QNetworkAddressEntry& e : nic.addressEntries()) {
            if (e.prefixLength() <= 0) continue;
            cache.append({ e.ip(), e.prefixLength(), kind });
        }
    }
    age.restart();
    return cache;
}

inline bool isPrivateV4(const QHostAddress& a)
{
    return a.isInSubnet(QHostAddress("10.0.0.0"), 8) || a.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
           a.isInSubnet(QHostAddress("192.168.0.0"), 16) || a.isInSubnet(QHostAddress("169.254.0.0"), 16) ||
           a.isInSubnet(QHostAddress("100.64.0.0"), 10);
}

inline Kind classify(const QHostAddress& host)
{
    if (host.isNull()) return Other;
    const bool v4 = host.protocol() == QAbstractSocket::IPv4Protocol;
    if (v4 && host.isInSubnet(QHostAddress("100.64.0.0"), 10)) return Tailscale;
    if (!v4 && host.isInSubnet(QHostAddress("fd7a:115c:a1e0::"), 48)) return Tailscale;
    int best = -1, bestPrefix = -1;
    for (const Nic& n : nics()) {
        if (n.ip.protocol() != host.protocol()) continue;
        if (!host.isInSubnet(n.ip, n.prefix)) continue;
        if (n.prefix > bestPrefix) { best = n.kind; bestPrefix = n.prefix; }
    }
    if (best == Local) return v4 ? Local : IPv6;
    if (best >= 0) return static_cast<Kind>(best);
    if (v4) return isPrivateV4(host) ? Other : Public;
    // IPv6 on no adapter: link-local / unique-local are "other", anything else is public.
    if (host.isInSubnet(QHostAddress("fe80::"), 10) || host.isInSubnet(QHostAddress("fc00::"), 7)) return Other;
    return Public;
}

inline Kind classify(const QString& address) { return classify(QHostAddress(address)); }

// The IPv4 addresses this computer's neighbour (ARP) table holds for a network card's MAC
// address: how the host's local address is found when it was only ever reached over another
// network. Read at most once a second.
inline QStringList neighbourAddresses(const QByteArray& mac)
{
    if (mac.size() != 6) return {};
    static QMutex mutex;
    static QElapsedTimer age;
    static QList<QPair<QString, QByteArray>> table;
    {
        QMutexLocker lock(&mutex);
        if (!age.isValid() || age.elapsed() >= 1000) {
            table = neighbourTable();
            age.restart();
        }
    }
    QStringList out;
    QMutexLocker lock(&mutex);
    for (const auto& e : std::as_const(table)) {
        if (e.second == mac && classify(e.first) == Local) out.append(e.first);
    }
    return out;
}

// ── This computer ─────────────────────────────────────────────────────────────────────────
// Phase Desk never connects to itself (the session would show its own screen inside itself).
// A host is this computer when it has one of this computer's addresses or network-card IDs.
// Container and virtual-machine bridges are left out: their addresses (172.17.0.1,
// 192.168.122.1, ...) are the same defaults on every computer that has them.
inline bool isSharedBridgeName(const QString& n)
{
    static const char* const prefixes[] = { "docker", "br-", "veth", "virbr", "vmnet", "vboxnet", "lxc", "podman", "cni" };
    for (const char* p : prefixes) {
        if (n.startsWith(QLatin1String(p))) return true;
    }
    return false;
}

struct Own { QList<QHostAddress> addrs; QList<QByteArray> macs; };

inline Own own()
{
    static QMutex mutex;
    static QElapsedTimer age;
    static Own cache;
    QMutexLocker lock(&mutex);
    if (age.isValid() && age.elapsed() < 1000) return cache;
    cache = Own();
    const auto all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& nic : all) {
        if ((nic.flags() & QNetworkInterface::IsLoopBack) != 0) continue;
        const QString n = nic.name().toLower();
        if (isSharedBridgeName(n)) continue;
        for (const QNetworkAddressEntry& e : nic.addressEntries()) cache.addrs.append(e.ip());
        const QByteArray hw = QByteArray::fromHex(nic.hardwareAddress().toLatin1().replace(":", ""));
        if (hw.size() == 6 && hw != QByteArray(6, '\0')) cache.macs.append(hw);
    }
    age.restart();
    return cache;
}

inline bool isOwnAddress(const QHostAddress& a)
{
    if (a.isNull()) return false;
    if (a.isLoopback()) return true;
    for (const QHostAddress& mine : own().addrs) {
        if (mine.isEqual(a, QHostAddress::TolerantConversion)) return true;
    }
    return false;
}

// An address as typed or stored: an IP or a host name, either with ":port".
inline bool isOwnHost(QString text)
{
    text = text.trimmed().toLower();
    if (text.isEmpty()) return false;
    if (text.startsWith('[')) { const int e = text.indexOf(']'); if (e > 0) text = text.mid(1, e - 1); }
    else if (text.count(':') == 1) text = text.section(':', 0, 0);
    if (text.endsWith('.')) text.chop(1);
    const QHostAddress a(text);
    if (!a.isNull()) return isOwnAddress(a);
    const QString me = QSysInfo::machineHostName().toLower();
    return text == QLatin1String("localhost") || text.endsWith(QLatin1String(".localhost")) ||
           (!me.isEmpty() && (text == me || text == me + QLatin1String(".local")));
}

inline bool isOwnMac(const QByteArray& mac)
{
    return mac.size() == 6 && own().macs.contains(mac);
}

}  // namespace PdNetwork
