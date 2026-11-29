#include "codectest.h"

#include <Limelight.h>

#include <QLocale>
#include <QObject>
#include <QSettings>
#include <QStringList>

#include <cmath>

namespace CodecTest {

static const char* const kCodecKeys[CodecCount] = { "av1", "hevc", "h264" };

static QString hostGroup(const QString& uuid)
{
    return QStringLiteral("codectest/") + uuid;
}

static QString kindGroup(const QString& uuid, Kind kind)
{
    return hostGroup(uuid) + (kind == Kind::Virtual ? QStringLiteral("/virtual") : QStringLiteral("/desktop"));
}

static QString modeKey(const Record& r)
{
    return QStringLiteral("%1x%2x%3%4%5").arg(r.width).arg(r.height).arg(r.fps)
        .arg(r.tenBit ? QStringLiteral("-hdr") : QString(), r.yuv444 ? QStringLiteral("-444") : QString());
}

bool Record::isEmpty() const
{
    if (choice >= 0) return false;
    for (const Trial& t : trials) {
        if (t.measured) return false;
    }
    return true;
}

void Record::clearResults()
{
    choice = -1;
    decidedAt = QDateTime();
    for (Trial& t : trials) t = Trial();
}

QString codecName(int codec)
{
    switch (codec) {
    case AV1:  return QStringLiteral("AV1");
    case HEVC: return QStringLiteral("HEVC");
    case H264: return QStringLiteral("H.264");
    default:   return QString();
    }
}

int codecOfFormat(int videoFormat)
{
    if (videoFormat & VIDEO_FORMAT_MASK_AV1)  return AV1;
    if (videoFormat & VIDEO_FORMAT_MASK_H265) return HEVC;
    if (videoFormat & VIDEO_FORMAT_MASK_H264) return H264;
    return -1;
}

// Reads the record in the group `settings` is in.
static Record readRecord(QSettings& s)
{
    Record r;
    r.width = s.value(QStringLiteral("width"), 0).toInt();
    r.height = s.value(QStringLiteral("height"), 0).toInt();
    r.fps = s.value(QStringLiteral("fps"), 0).toInt();
    r.tenBit = s.value(QStringLiteral("hdr"), false).toBool();
    r.yuv444 = s.value(QStringLiteral("yuv444"), false).toBool();
    r.hostCodecModes = s.value(QStringLiteral("modes"), 0).toInt();
    r.hostGpu = s.value(QStringLiteral("gpu")).toString();
    r.choice = s.value(QStringLiteral("choice"), -1).toInt();
    if (r.choice < -1 || r.choice >= CodecCount) r.choice = -1;
    r.decidedAt = s.value(QStringLiteral("decided")).toDateTime();
    r.writtenAt = s.value(QStringLiteral("written")).toDateTime();
    for (int c = 0; c < CodecCount; c++) {
        s.beginGroup(QLatin1String(kCodecKeys[c]));
        Trial& t = r.trials[c];
        t.measured = s.value(QStringLiteral("measured"), false).toBool();
        t.keepsUp = s.value(QStringLiteral("keepsup"), false).toBool();
        t.hostMs = s.value(QStringLiteral("hostms"), 0.0).toDouble();
        t.latePct = s.value(QStringLiteral("late"), 0.0).toDouble();
        s.endGroup();
    }
    return r;
}

Record find(const QString& uuid, Kind kind, int width, int height, int fps, bool tenBit, bool yuv444,
            int hostCodecModes, const QString& hostGpu, QString* why)
{
    Record fresh;
    fresh.width = width;
    fresh.height = height;
    fresh.fps = fps;
    fresh.tenBit = tenBit;
    fresh.yuv444 = yuv444;
    fresh.hostCodecModes = hostCodecModes;
    fresh.hostGpu = hostGpu;
    if (uuid.isEmpty() || width <= 0 || height <= 0 || fps <= 0) {
        if (why) *why = QStringLiteral("nothing to look up");
        return fresh;
    }

    QSettings s;
    s.beginGroup(kindGroup(uuid, kind));
    const double load = double(width) * height * fps;
    Record best;
    double bestRatio = 0;
    bool otherHardware = false;
    const QStringList modes = s.childGroups();
    for (const QString& mode : modes) {
        s.beginGroup(mode);
        Record r = readRecord(s);
        s.endGroup();
        if (r.hostCodecModes != hostCodecModes || r.hostGpu != hostGpu) {
            // Tested on other hardware: none of it says anything about this one.
            otherHardware = true;
            continue;
        }
        if (r.width <= 0 || r.height <= 0 || r.fps <= 0) continue;
        if (r.tenBit != tenBit || r.yuv444 != yuv444) continue;
        // How far apart, as a factor of at least 1, so a stream twice as heavy and one half
        // as heavy are equally far.
        double ratio = load / (double(r.width) * r.height * r.fps);
        if (ratio < 1) ratio = 1 / ratio;
        if (ratio <= 1.25 && (bestRatio == 0 || ratio < bestRatio)) {
            best = r;
            bestRatio = ratio;
        }
    }
    if (otherHardware) {
        // Deleted rather than left to age out: the summary in Settings would go on showing
        // results for hardware the host no longer has.
        for (const QString& mode : modes) {
            s.beginGroup(mode);
            const bool other = s.value(QStringLiteral("modes"), 0).toInt() != hostCodecModes ||
                               s.value(QStringLiteral("gpu")).toString() != hostGpu;
            s.endGroup();
            if (other) s.remove(mode);
        }
    }
    s.endGroup();

    if (bestRatio == 0) {
        if (why) *why = otherHardware ? QStringLiteral("the host's codecs or GPU changed since its last test")
                                      : QStringLiteral("no test yet for a stream like this one");
        return fresh;
    }
    if (why) {
        *why = QStringLiteral("tested at %1x%2, %3 FPS").arg(best.width).arg(best.height).arg(best.fps);
    }
    return best;
}

void save(const QString& uuid, Kind kind, const Record& record)
{
    if (uuid.isEmpty() || record.width <= 0 || record.height <= 0 || record.fps <= 0) return;

    QSettings s;
    s.beginGroup(kindGroup(uuid, kind));
    const QString key = modeKey(record);

    // One record per kind of stream, the oldest dropped first.
    QStringList modes = s.childGroups();
    modes.removeAll(key);
    while (modes.size() >= kMaxRecords) {
        QString oldest;
        QDateTime oldestAt;
        for (const QString& mode : std::as_const(modes)) {
            const QDateTime at = s.value(mode + QStringLiteral("/written")).toDateTime();
            if (oldest.isEmpty() || !at.isValid() || at < oldestAt) {
                oldest = mode;
                oldestAt = at;
                if (!at.isValid()) break;
            }
        }
        s.remove(oldest);
        modes.removeAll(oldest);
    }

    s.remove(key);
    s.beginGroup(key);
    s.setValue(QStringLiteral("width"), record.width);
    s.setValue(QStringLiteral("height"), record.height);
    s.setValue(QStringLiteral("fps"), record.fps);
    s.setValue(QStringLiteral("hdr"), record.tenBit);
    s.setValue(QStringLiteral("yuv444"), record.yuv444);
    s.setValue(QStringLiteral("modes"), record.hostCodecModes);
    s.setValue(QStringLiteral("gpu"), record.hostGpu);
    s.setValue(QStringLiteral("choice"), record.choice);
    if (record.decidedAt.isValid()) s.setValue(QStringLiteral("decided"), record.decidedAt);
    s.setValue(QStringLiteral("written"), QDateTime::currentDateTimeUtc());
    for (int c = 0; c < CodecCount; c++) {
        const Trial& t = record.trials[c];
        if (!t.measured) continue;
        s.beginGroup(QLatin1String(kCodecKeys[c]));
        s.setValue(QStringLiteral("measured"), true);
        s.setValue(QStringLiteral("keepsup"), t.keepsUp);
        s.setValue(QStringLiteral("hostms"), std::round(t.hostMs * 100) / 100);
        s.setValue(QStringLiteral("late"), std::round(t.latePct * 100) / 100);
        s.endGroup();
    }
    s.endGroup();
    s.endGroup();
    // Now, not whenever QSettings would: the session window that wrote this may be closed
    // the moment the stream ends.
    s.sync();
}

void forgetHost(const QString& uuid)
{
    if (uuid.isEmpty()) return;
    QSettings s;
    s.remove(hostGroup(uuid));
    s.sync();
}

bool tooSlow(double hostMs, double latePct, int fps)
{
    if (fps <= 0 || hostMs <= 0) return false;
    const double frameMs = 1000.0 / fps;
    return hostMs > frameMs || (latePct > 1.0 && hostMs > 0.75 * frameMs);
}

Plan plan(const QList<int>& formats, const Record& r)
{
    Plan p;
    if (formats.isEmpty()) return p;

    // The candidates, in the list's order: each codec that has a format with the same HDR
    // and 4:4:4 as the first one, and where that format is. Each format is a single bit, in
    // the 10-bit and 4:4:4 masks or not: what is compared is what the masks say.
    auto kind = [](int f) {
        return ((f & VIDEO_FORMAT_MASK_10BIT) ? 1 : 0) | ((f & VIDEO_FORMAT_MASK_YUV444) ? 2 : 0);
    };
    const int attrs = kind(formats.front());
    QList<int> order;
    int indexOf[CodecCount] = { -1, -1, -1 };
    for (int i = 0; i < formats.size(); i++) {
        if (kind(formats[i]) != attrs) continue;
        const int c = codecOfFormat(formats[i]);
        if (c >= 0 && indexOf[c] < 0) {
            indexOf[c] = i;
            order.append(c);
        }
    }
    if (order.isEmpty()) return p;

    auto use = [&](int c) {
        p.codec = c;
        p.formatIndex = indexOf[c];
    };

    if (r.choice >= 0 && indexOf[r.choice] >= 0) {
        use(r.choice);
        return p;
    }

    // A choice this stream can't use counts as not made: the codecs found too slow still are.
    QList<int> open;
    for (int c : std::as_const(order)) {
        const Trial& t = r.trials[c];
        if (!(t.measured && !t.keepsUp)) open.append(c);
    }
    if (open.isEmpty()) {
        int best = order.front();
        for (int c : std::as_const(order)) {
            if (r.trials[c].hostMs < r.trials[best].hostMs) best = c;
        }
        use(best);
        p.conclude = true;
        return p;
    }
    use(open.front());
    if (open.size() > 1) {
        p.next = open[1];
        p.test = true;
    }
    else if (open.size() < order.size()) {
        // The others were too slow: this one is what is left.
        p.conclude = true;
    }
    return p;
}

static QString ms(double v)
{
    return QLocale().toString(v, 'f', 1) + QStringLiteral(" ms");
}

QString describe(const Record& r)
{
    QStringList tried;
    for (int c = 0; c < CodecCount; c++) {
        const Trial& t = r.trials[c];
        if (!t.measured) continue;
        QString line = codecName(c) + QLatin1Char(' ') + ms(t.hostMs);
        if (tried.isEmpty()) line += QObject::tr(" per frame");
        if (!t.keepsUp) line += QObject::tr(", too slow");
        tried.append(line);
    }
    QString at = QObject::tr("at %1×%2, %3 FPS").arg(r.width).arg(r.height).arg(r.fps);
    if (r.tenBit) at += QObject::tr(", HDR");
    if (r.yuv444) at += QObject::tr(", 4:4:4");
    if (r.choice < 0) {
        return tried.isEmpty() ? QObject::tr("testing %1").arg(at)
                               : QObject::tr("testing %1 (%2)").arg(at, tried.join(QStringLiteral(" · ")));
    }
    const QString when = r.decidedAt.isValid()
        ? QLocale().toString(r.decidedAt.toLocalTime().date(), QStringLiteral("d MMM"))
        : QString();
    if (tried.isEmpty()) {
        return QObject::tr("%1 %2").arg(codecName(r.choice), at);
    }
    return QObject::tr("%1 %2 (tested %3: %4)")
        .arg(codecName(r.choice), at, when, tried.join(QStringLiteral(" · ")));
}

QString summaryForHost(const QString& uuid, const QString& hostName)
{
    if (uuid.isEmpty()) return QString();
    QStringList lines;
    QSettings s;
    for (Kind kind : { Kind::Desktop, Kind::Virtual }) {
        s.beginGroup(kindGroup(uuid, kind));
        const QStringList modes = s.childGroups();
        for (const QString& mode : modes) {
            s.beginGroup(mode);
            const Record r = readRecord(s);
            s.endGroup();
            if (r.isEmpty()) continue;
            const QString who = kind == Kind::Virtual ? QObject::tr("%1, virtual display").arg(hostName) : hostName;
            lines.append(who + QStringLiteral(": ") + describe(r));
        }
        s.endGroup();
    }
    return lines.join(QLatin1Char('\n'));
}

}
