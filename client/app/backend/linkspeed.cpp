#include "linkspeed.h"

#include <QtGlobal>

#ifdef Q_OS_WIN32
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#endif

#ifdef Q_OS_LINUX
#include <QFile>
#include <QNetworkInterface>
#include <QUdpSocket>
#include <QObject>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <vector>
#endif

namespace LinkSpeed
{

#ifdef Q_OS_WIN32

// Some virtual adapters report a nonsense rate (0, or 0xFFFF...). Anything outside a
// plausible Ethernet range is treated as "no usable rate" rather than propagated.
static bool plausibleMbps(quint64 mbps)
{
    return mbps > 0 && mbps <= 400000;   // 400 Gbps ceiling: generous, still catches garbage
}

Info probeForHost(const QHostAddress& host)
{
    Info info;

    if (host.isNull()) {
        info.reason = QObject::tr("no address for this host yet");
        return info;
    }

    // Ask the routing table which interface would carry traffic to this host. Same approach
    // StreamTweak uses on the host side, and it costs no packets.
    DWORD ifIndex = 0;
    DWORD ret = 0;

    if (host.protocol() == QAbstractSocket::IPv4Protocol) {
        sockaddr_in sa;
        ZeroMemory(&sa, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_addr.S_un.S_addr = htonl(host.toIPv4Address());
        ret = GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&sa), &ifIndex);
    }
    else {
        sockaddr_in6 sa;
        ZeroMemory(&sa, sizeof(sa));
        sa.sin6_family = AF_INET6;
        Q_IPV6ADDR a = host.toIPv6Address();
        memcpy(&sa.sin6_addr, &a, sizeof(a));
        ret = GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&sa), &ifIndex);
    }

    if (ret != NO_ERROR || ifIndex == 0) {
        info.reason = QObject::tr("the route to this host could not be determined");
        return info;
    }

    MIB_IF_ROW2 row;
    ZeroMemory(&row, sizeof(row));
    row.InterfaceIndex = static_cast<NET_IFINDEX>(ifIndex);
    if (GetIfEntry2(&row) != NO_ERROR) {
        info.reason = QObject::tr("the network adapter could not be inspected");
        return info;
    }

    info.adapterName = QString::fromWCharArray(row.Alias);

    // HardwareInterface is the discriminator that matters: Tailscale, WireGuard and Hyper-V
    // switches can present as Ethernet-typed, but none of them are hardware.
    if (!row.InterfaceAndOperStatusFlags.HardwareInterface) {
        info.status = Status::Virtual;
        info.reason = QObject::tr("this device reaches the host through a VPN or virtual adapter");
        return info;
    }

    if (row.Type == IF_TYPE_IEEE80211) {
        info.status = Status::Wireless;
        info.reason = QObject::tr("this device reaches the host over Wi-Fi");
        return info;
    }

    if (row.Type != IF_TYPE_ETHERNET_CSMACD) {
        info.status = Status::Virtual;
        info.reason = QObject::tr("this device reaches the host over a non-Ethernet adapter");
        return info;
    }

    quint64 mbps = static_cast<quint64>(row.TransmitLinkSpeed) / 1000000ULL;
    if (!plausibleMbps(mbps)) {
        info.status = Status::NoLinkSpeed;
        info.reason = QObject::tr("this adapter does not report a link speed");
        return info;
    }

    info.status = Status::Wired;
    info.mbps   = mbps;
    return info;
}

Info probeDefaultRoute()
{
    // Any off-link address resolves to the default-route interface; nothing is sent.
    return probeForHost(QHostAddress(QStringLiteral("8.8.8.8")));
}

#elif defined(Q_OS_LINUX)

namespace {

// ── nl80211, the kernel's Wi-Fi interface, over a plain generic-netlink socket ─────────────
// No library and no extra sandbox permission: the Flatpak already shares the network, and
// netlink is part of it. Only reads; the answer is the rate the access point last used to
// send to this device, which is the direction a session's video travels.

struct NlSocket {
    int fd = -1;
    unsigned seq = 1;
    NlSocket() { fd = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC); }
    ~NlSocket() { if (fd >= 0) ::close(fd); }
};

void putAttr(std::vector<char>& msg, uint16_t type, const void* data, uint16_t len)
{
    nlattr a;
    a.nla_len = NLA_HDRLEN + len;
    a.nla_type = type;
    const size_t at = msg.size();
    msg.resize(at + NLA_ALIGN(a.nla_len), 0);
    std::memcpy(msg.data() + at, &a, sizeof(a));
    std::memcpy(msg.data() + at + NLA_HDRLEN, data, len);
}

bool sendGenl(NlSocket& s, uint16_t family, uint8_t cmd, uint16_t flags, const std::vector<char>& attrs)
{
    std::vector<char> msg(NLMSG_HDRLEN + GENL_HDRLEN, 0);
    msg.insert(msg.end(), attrs.begin(), attrs.end());
    auto* nh = reinterpret_cast<nlmsghdr*>(msg.data());
    nh->nlmsg_len = msg.size();
    nh->nlmsg_type = family;
    nh->nlmsg_flags = NLM_F_REQUEST | flags;
    nh->nlmsg_seq = s.seq++;
    auto* gh = reinterpret_cast<genlmsghdr*>(msg.data() + NLMSG_HDRLEN);
    gh->cmd = cmd;
    gh->version = 1;
    sockaddr_nl to = {};
    to.nl_family = AF_NETLINK;
    return ::sendto(s.fd, msg.data(), msg.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == ssize_t(msg.size());
}

// Calls fn(attr) for each attribute in [data, data+len).
template <typename F>
void eachAttr(const char* data, int len, F fn)
{
    while (len >= int(NLA_HDRLEN)) {
        const auto* a = reinterpret_cast<const nlattr*>(data);
        if (a->nla_len < NLA_HDRLEN || a->nla_len > len) return;
        fn(a->nla_type & NLA_TYPE_MASK, data + NLA_HDRLEN, int(a->nla_len - NLA_HDRLEN));
        const int step = NLA_ALIGN(a->nla_len);
        data += step;
        len -= step;
    }
}

// Receives until NLMSG_DONE (dump) or one message; calls fn(attrs, len) per genl message.
template <typename F>
bool receiveGenl(NlSocket& s, F fn)
{
    std::vector<char> buf(32768);
    timeval tv = { 0, 300000 };
    ::setsockopt(s.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    for (int rounds = 0; rounds < 32; rounds++) {
        const ssize_t n = ::recv(s.fd, buf.data(), buf.size(), 0);
        if (n <= 0) return false;
        int left = int(n);
        for (auto* nh = reinterpret_cast<nlmsghdr*>(buf.data()); NLMSG_OK(nh, left); nh = NLMSG_NEXT(nh, left)) {
            if (nh->nlmsg_type == NLMSG_DONE) return true;
            if (nh->nlmsg_type == NLMSG_ERROR) {
                const auto* err = reinterpret_cast<const nlmsgerr*>(NLMSG_DATA(nh));
                return err->error == 0;
            }
            const char* attrs = reinterpret_cast<const char*>(NLMSG_DATA(nh)) + GENL_HDRLEN;
            fn(attrs, int(nh->nlmsg_len) - int(NLMSG_HDRLEN + GENL_HDRLEN));
            if (!(nh->nlmsg_flags & NLM_F_MULTI)) return true;
        }
    }
    return false;
}

// The Wi-Fi rate on interface ifindex, in Mbps; 0 when it cannot be read.
quint64 wifiMbps(int ifindex)
{
    NlSocket s;
    if (s.fd < 0) return 0;

    std::vector<char> attrs;
    putAttr(attrs, CTRL_ATTR_FAMILY_NAME, NL80211_GENL_NAME, sizeof(NL80211_GENL_NAME));
    if (!sendGenl(s, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0, attrs)) return 0;
    uint16_t family = 0;
    receiveGenl(s, [&](const char* d, int len) {
        eachAttr(d, len, [&](int type, const char* v, int vlen) {
            if (type == CTRL_ATTR_FAMILY_ID && vlen >= 2) std::memcpy(&family, v, 2);
        });
    });
    if (family == 0) return 0;

    attrs.clear();
    const uint32_t idx = uint32_t(ifindex);
    putAttr(attrs, NL80211_ATTR_IFINDEX, &idx, sizeof(idx));
    if (!sendGenl(s, family, NL80211_CMD_GET_STATION, NLM_F_DUMP, attrs)) return 0;

    // Rates are in units of 100 kbit/s. RX is what this device receives: the session's video.
    quint64 rx = 0, tx = 0;
    auto rateOf = [](const char* d, int len) {
        quint64 r = 0;
        eachAttr(d, len, [&](int type, const char* v, int vlen) {
            if (type == NL80211_RATE_INFO_BITRATE32 && vlen >= 4) { uint32_t x; std::memcpy(&x, v, 4); r = x; }
            else if (type == NL80211_RATE_INFO_BITRATE && vlen >= 2 && r == 0) { uint16_t x; std::memcpy(&x, v, 2); r = x; }
        });
        return r;
    };
    receiveGenl(s, [&](const char* d, int len) {
        eachAttr(d, len, [&](int type, const char* v, int vlen) {
            if (type != NL80211_ATTR_STA_INFO) return;
            eachAttr(v, vlen, [&](int t2, const char* v2, int l2) {
                if (t2 == NL80211_STA_INFO_RX_BITRATE) rx = (std::max)(rx, rateOf(v2, l2));
                else if (t2 == NL80211_STA_INFO_TX_BITRATE) tx = (std::max)(tx, rateOf(v2, l2));
            });
        });
    });
    return (rx ? rx : tx) / 10;
}

QByteArray readNet(const QString& name, const char* file)
{
    QFile f(QStringLiteral("/sys/class/net/") + name + QLatin1Char('/') + QLatin1String(file));
    return f.open(QIODevice::ReadOnly) ? f.readAll().trimmed() : QByteArray();
}

}

Info probeForHost(const QHostAddress& host)
{
    Info info;
    if (host.isNull()) {
        info.reason = QObject::tr("no address for this host yet");
        return info;
    }

    // The interface the kernel would send to the host from. Connecting a UDP socket only
    // consults the routing table; nothing is sent.
    QUdpSocket route;
    route.connectToHost(host, 9);
    if (!route.waitForConnected(200)) {
        info.reason = QObject::tr("no route to the host");
        return info;
    }
    const QHostAddress source = route.localAddress();
    QNetworkInterface iface;
    for (const QNetworkInterface& ni : QNetworkInterface::allInterfaces()) {
        for (const QNetworkAddressEntry& e : ni.addressEntries()) {
            if (e.ip() == source) { iface = ni; break; }
        }
        if (iface.isValid()) break;
    }
    if (!iface.isValid()) {
        info.reason = QObject::tr("no route to the host");
        return info;
    }

    const QString name = iface.name();
    info.adapterName = name;
    const QString path = QStringLiteral("/sys/class/net/") + name;
    if (QFile::exists(path + QStringLiteral("/wireless")) || QFile::exists(path + QStringLiteral("/phy80211"))) {
        info.status = Status::Wireless;
        info.mbps = wifiMbps(iface.index());
        info.reason = QObject::tr("this device reaches the host over Wi-Fi");
        return info;
    }
    if (!QFile::exists(path + QStringLiteral("/device"))) {
        info.status = Status::Virtual;
        info.reason = QObject::tr("this device reaches the host over a VPN or virtual adapter");
        return info;
    }
    bool ok = false;
    const qlonglong mbps = readNet(name, "speed").toLongLong(&ok);
    if (!ok || mbps <= 0 || mbps > 400000) {
        info.status = Status::NoLinkSpeed;
        info.reason = QObject::tr("this adapter does not report a link speed");
        return info;
    }
    info.status = Status::Wired;
    info.mbps = quint64(mbps);
    return info;
}

Info probeDefaultRoute()
{
    // A documentation address: it resolves to the default-route interface; nothing is sent.
    return probeForHost(QHostAddress(QStringLiteral("192.0.2.1")));
}

#else

Info probeForHost(const QHostAddress&)
{
    Info info;
    info.reason = QObject::tr("link speed is not available on this system");
    return info;
}

Info probeDefaultRoute()
{
    return probeForHost(QHostAddress());
}

#endif

}
