#include "logsandcache.h"

#include "path.h"
#include "logfile.h"
#include "backend/boxartmanager.h"

#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QSettings>
#include <QUrl>

#define SER_LOGDIRCHOICE "logs/dirChoice"
#define SER_LOGCUSTOMDIR "logs/customDir"

namespace {

const QStringList k_LogPattern  { QStringLiteral("PhaseDesk-*.log") };
const QStringList k_DumpPattern { QStringLiteral("PhaseDesk-*.dmp") };

QString sizeText(qint64 bytes)
{
    return QLocale(QLocale::English).formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

// StreamLight is English-only and loads no translation, so tr()'s %n plurals would print
// "(s)" literally: the two forms are spelled out here instead.
QString count(int n, const char* one, const char* many)
{
    return QString::number(n) + QLatin1Char(' ') + QLatin1String(n == 1 ? one : many);
}

QString sameFile(const QString& path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(path) : canonical;
}

void openFolder(const QString& dir)
{
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

} // namespace

LogsAndCache* LogsAndCache::get(QQmlEngine*)
{
    static LogsAndCache* instance = new LogsAndCache();
    return instance;
}

LogsAndCache::LogsAndCache(QObject* parent)
    : QObject(parent)
{
    QSettings settings;
    m_LogDirChoice = settings.value(SER_LOGDIRCHOICE, Path::LDC_DEFAULT).toInt();
    m_CustomDir = settings.value(SER_LOGCUSTOMDIR).toString();

    // Path::initialize() falls back to the default folder when the chosen one cannot be
    // written. Say what is really in use rather than what was asked for.
    if (sameFile(Path::logDirForChoice(m_LogDirChoice, m_CustomDir)) != sameFile(Path::getLogDir())) {
        m_LogDirChoice = Path::LDC_DEFAULT;
    }
    refresh();
}

QString LogsAndCache::logDir() const
{
    return QDir::toNativeSeparators(Path::getLogDir());
}

QString LogsAndCache::coverDir() const
{
    return QDir::toNativeSeparators(Path::getBoxArtCacheDir());
}

void LogsAndCache::refresh()
{
    const QDir logs(Path::getLogDir());
    const QFileInfoList logFiles = logs.entryInfoList(k_LogPattern, QDir::Files);
    const QFileInfoList dumpFiles = logs.entryInfoList(k_DumpPattern, QDir::Files);
    qint64 logBytes = 0;
    for (const QFileInfo& f : logFiles)  logBytes += f.size();
    for (const QFileInfo& f : dumpFiles) logBytes += f.size();

    // The running log may sit in another folder only when stderr was redirected (no file),
    // so "old" is every log here except the one being written.
    const QString current = sameFile(LogFile::currentPath());
    m_OldLogs = 0;
    for (const QFileInfo& f : logFiles) {
        if (sameFile(f.filePath()) != current) m_OldLogs++;
    }
    m_Dumps = dumpFiles.size();
    m_LogSummary = count(logFiles.size(), "log", "logs") + QStringLiteral(" · ")
                 + count(m_Dumps, "crash dump", "crash dumps") + QStringLiteral(" · ")
                 + sizeText(logBytes);

    m_Covers = 0;
    qint64 coverBytes = 0;
    QDirIterator it(Path::getBoxArtCacheDir(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        m_Covers++;
        coverBytes += it.fileInfo().size();
    }
    m_CoverSummary = count(m_Covers, "cover", "covers") + QStringLiteral(" · ") + sizeText(coverBytes);

    emit changed();
}

void LogsAndCache::copyServiceLog()
{
#ifdef Q_OS_WIN32
    // Same folder as TvStore::logFolder() in service/tvstore.cpp.
    const QString programData = qEnvironmentVariable("ProgramData", QStringLiteral("C:/ProgramData"));
    const QString source = QDir::fromNativeSeparators(programData)
                           + QStringLiteral("/FoggyBytes/StreamLight/logs/service.log");

    QByteArray text;
    for (const QString& path : { source + QStringLiteral(".1"), source }) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) text += file.readAll();
    }
    if (text.isEmpty()) return;   // no service here, or nothing logged yet

    QSaveFile copy(QDir(Path::getLogDir()).filePath(QStringLiteral("StreamLightService.log")));
    if (!copy.open(QIODevice::WriteOnly) || copy.write(text) != text.size() || !copy.commit()) {
        qWarning() << "Could not copy the TV service's log into" << Path::getLogDir();
    }
#endif
}

void LogsAndCache::openLogFolder()
{
    copyServiceLog();
    openFolder(Path::getLogDir());
}

QString LogsAndCache::clearLogs()
{
    const QDir logs(Path::getLogDir());
    const QString current = sameFile(LogFile::currentPath());
    int removedLogs = 0, removedDumps = 0, failed = 0;

    for (const QFileInfo& f : logs.entryInfoList(k_LogPattern, QDir::Files)) {
        if (sameFile(f.filePath()) == current) continue;
        if (QFile::remove(f.filePath())) removedLogs++; else failed++;
    }
    for (const QFileInfo& f : logs.entryInfoList(k_DumpPattern, QDir::Files)) {
        if (QFile::remove(f.filePath())) removedDumps++; else failed++;
    }
    qInfo() << "Cleared logs:" << removedLogs << "logs," << removedDumps << "dumps," << failed << "failed";

    refresh();
    QString text = QStringLiteral("Removed ") + count(removedLogs, "log", "logs") + QStringLiteral(" · ")
                 + count(removedDumps, "crash dump", "crash dumps");
    if (failed > 0) {
        text += QStringLiteral(" · ") + count(failed, "file", "files") + QStringLiteral(" in use not removed");
    }
    return text + QStringLiteral(" · ") + tr("the current log is kept");
}
