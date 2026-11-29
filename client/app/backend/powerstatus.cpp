#include "powerstatus.h"

#include <QtGlobal>

#ifdef Q_OS_WIN32
#include <windows.h>
#endif

#ifdef Q_OS_LINUX
#include <QDir>
#include <QFile>
#endif

// How often the state is re-read. Small enough that plugging a handheld in shows up while the
// user's hand is still on the cable, cheap enough that it does not matter that it never stops:
// GetSystemPowerStatus reads values the power manager already holds.
static const int PollIntervalMs = 5000;

PowerStatus* PowerStatus::get(QQmlEngine*)
{
    static PowerStatus* instance = new PowerStatus();
    return instance;
}

PowerStatus::PowerStatus(QObject* parent)
    : QObject(parent)
{
    connect(&m_Timer, &QTimer::timeout, this, &PowerStatus::refresh);
    m_Timer.start(PollIntervalMs);

    // Read once now, so the first frame is already right instead of empty for five seconds.
    refresh();
}

#ifdef Q_OS_LINUX
namespace {
QByteArray readSys(const QString& dir, const char* name)
{
    QFile f(dir + QLatin1Char('/') + QLatin1String(name));
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll().trimmed();
}
}
#endif

void PowerStatus::read(bool& present, int& percent, bool& pluggedIn, bool& charging)
{
    present   = false;
    percent   = -1;
    pluggedIn = false;
    charging  = false;
#ifdef Q_OS_WIN32
    SYSTEM_POWER_STATUS status;
    if (GetSystemPowerStatus(&status)) {
        // BatteryFlag is 255 when Windows cannot tell, and carries 128 for "no system battery".
        const bool flagValid = (status.BatteryFlag != BYTE(255));
        const bool noBattery = flagValid && (status.BatteryFlag & 128);

        // 255 means unknown here too. Requiring a real number before claiming a battery exists
        // keeps a half-drawn gauge off screens we know nothing about.
        if (status.BatteryLifePercent <= 100) {
            percent = status.BatteryLifePercent;
        }

        present   = !noBattery && percent >= 0;
        pluggedIn = (status.ACLineStatus == 1);

        // Bit 8 is the authoritative "currently charging". Trusting it matters on handhelds
        // with a charge limit — an Ally parked at 80% on mains is plugged in and not charging,
        // and inferring from "plugged and below full" would show it filling forever.
        if (flagValid) {
            charging = (status.BatteryFlag & 8) != 0;
        }
        else {
            charging = pluggedIn && percent >= 0 && percent < 100;
        }
    }
#endif


#ifdef Q_OS_LINUX
    // The kernel's power supplies, readable inside the Flatpak sandbox. Batteries with scope
    // "Device" are a mouse's or a controller's, not this computer's, and are left out. Several
    // system batteries (some laptops have two) count as one, weighted by their capacity.
    const QString root = QStringLiteral("/sys/class/power_supply");
    double nowSum = 0, fullSum = 0, capSum = 0;
    int capCount = 0;
    bool anyCharging = false, anyDischarging = false;
    for (const QString& name : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString dir = root + QLatin1Char('/') + name;
        const QByteArray type = readSys(dir, "type");
        if (type == "Mains" || type == "USB") {
            if (readSys(dir, "online") == "1")
                pluggedIn = true;
            continue;
        }
        if (type != "Battery" || readSys(dir, "scope") == "Device" || readSys(dir, "present") == "0")
            continue;

        bool okNow = false, okFull = false;
        double now = readSys(dir, "energy_now").toDouble(&okNow);
        double full = readSys(dir, "energy_full").toDouble(&okFull);
        if (!okNow || !okFull) {
            now = readSys(dir, "charge_now").toDouble(&okNow);
            full = readSys(dir, "charge_full").toDouble(&okFull);
        }
        if (okNow && okFull && full > 0) {
            nowSum += now;
            fullSum += full;
        }
        bool okCap = false;
        const int cap = readSys(dir, "capacity").toInt(&okCap);
        if (okCap) {
            capSum += cap;
            capCount++;
        }
        const QByteArray st = readSys(dir, "status");
        if (st == "Charging") anyCharging = true;
        if (st == "Discharging") anyDischarging = true;
    }
    if (fullSum > 0)
        percent = qBound(0, int(nowSum * 100.0 / fullSum + 0.5), 100);
    else if (capCount > 0)
        percent = qBound(0, int(capSum / capCount + 0.5), 100);
    present = percent >= 0;
    charging = anyCharging;
    // A laptop whose charger reports nothing still says "Discharging" on its battery.
    if (present && anyDischarging && !anyCharging)
        pluggedIn = false;
#endif
}

void PowerStatus::refresh()
{
    bool present, pluggedIn, charging;
    int percent;
    read(present, percent, pluggedIn, charging);

    if (present == m_Present && percent == m_Percent &&
        pluggedIn == m_PluggedIn && charging == m_Charging) {
        return;
    }

    m_Present   = present;
    m_Percent   = percent;
    m_PluggedIn = pluggedIn;
    m_Charging  = charging;
    emit changed();
}
