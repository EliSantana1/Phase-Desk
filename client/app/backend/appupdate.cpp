#include "appupdate.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>
#include <QtDebug>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif
#ifdef Q_OS_LINUX
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#endif

namespace {

// Where Phase Desk is released. The release tags are "v<version>".
const QString kRepo = QStringLiteral("EliSantana1/Phase-Desk");

const QString kEnabled   = QStringLiteral("update/check");
const QString kLastCheck = QStringLiteral("update/lastCheck");   // UTC time of the last answer
const QString kLatest    = QStringLiteral("update/latest");      // newest release, "0.2.0"
const QString kLatestTag = QStringLiteral("update/latestTag");   // its tag, "v0.2.0"
const QString kIgnored   = QStringLiteral("update/ignored");     // "Ignore This Version"
const QString kSetupUrl  = QStringLiteral("update/setupUrl");    // its Phase Desk Setup (Windows)
const QString kSetupSha  = QStringLiteral("update/setupSha256"); // and GitHub's SHA-256 of it

// About once an hour: the hourly timer finds the last answer at least this old. A new release
// is offered within an hour, and GitHub's limit (60 requests an hour per address) stays far away.
constexpr qint64 kIntervalSecs = 55 * 60;

bool isNewer(const QString& version)
{
    const QVersionNumber latest = QVersionNumber::fromString(version);
    return !latest.isNull() && latest > QVersionNumber::fromString(QStringLiteral(VERSION_STR));
}

#ifdef Q_OS_WIN
// Installed by Phase Desk Setup (its uninstall entry points at this folder), so Setup can
// update it in place.
bool installedBySetup()
{
    QSettings uninstall(QStringLiteral("HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PhaseDesk"),
                        QSettings::Registry64Format);
    const QString location = uninstall.value(QStringLiteral("InstallLocation")).toString();
    return !location.isEmpty() &&
           QDir::cleanPath(location).compare(QDir::cleanPath(QCoreApplication::applicationDirPath()), Qt::CaseInsensitive) == 0;
}
#endif

#ifdef Q_OS_LINUX
const QString kPortal      = QStringLiteral("org.freedesktop.portal.Flatpak");
const QString kPortalPath  = QStringLiteral("/org/freedesktop/portal/Flatpak");
const QString kMonitorFace = QStringLiteral("org.freedesktop.portal.Flatpak.UpdateMonitor");
constexpr uint kSpawnLatestVersion = 2;   // FLATPAK_SPAWN_FLAGS_LATEST_VERSION

// A NUL-terminated byte string, as the portal's "ay" arguments are read.
QByteArray bytes(const QString& text)
{
    QByteArray out = text.toUtf8();
    out.append('\0');
    return out;
}
#endif

}

AppUpdate* AppUpdate::get(QQmlEngine*)
{
    static AppUpdate* instance = new AppUpdate();
    return instance;
}

AppUpdate::AppUpdate(QObject* parent)
    : QObject(parent)
{
    // An app left open for days still hears about a release; check() itself keeps it to about
    // one request an hour.
    m_Timer = new QTimer(this);
    m_Timer->setInterval(60 * 60 * 1000);
    connect(m_Timer, &QTimer::timeout, this, &AppUpdate::check);
    m_Timer->start();
    removeOldDownloads();
}

QNetworkAccessManager* AppUpdate::nam()
{
    if (!m_Nam) m_Nam = new QNetworkAccessManager(this);
    return m_Nam;
}

bool AppUpdate::enabled() const
{
    return QSettings().value(kEnabled, true).toBool();
}

void AppUpdate::setEnabled(bool on)
{
    if (on == enabled()) return;
    QSettings().setValue(kEnabled, on);
    emit changed();
    if (on) check();
}

QString AppUpdate::available() const
{
    if (m_Dismissed || !enabled()) return QString();
    QSettings settings;
    const QString latest = settings.value(kLatest).toString();
    if (latest.isEmpty() || latest == settings.value(kIgnored).toString() || !isNewer(latest)) return QString();
    return latest;
}

void AppUpdate::setStatus(const QString& status, bool busy)
{
    m_Status = status;
    m_Busy = busy;
    emit changed();
}

void AppUpdate::check()
{
    // The QML self-test loads every page offline; it must not reach the network.
    if (!enabled() || m_Checking || m_Busy || qEnvironmentVariableIsSet("PD_QML_SELFTEST")) return;

    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QDateTime last = QSettings().value(kLastCheck).toDateTime();
    if (last.isValid() && last <= now && last.secsTo(now) < kIntervalSecs) return;
    request();
}

void AppUpdate::checkNow()
{
    if (m_Busy || qEnvironmentVariableIsSet("PD_QML_SELFTEST")) return;
    m_UserCheck = true;
    m_CheckResult.clear();
    if (m_Checking) {   // an automatic check is already asking: its answer is shown
        emit changed();
        return;
    }
    request();
    emit changed();
}

void AppUpdate::finishUserCheck(const QString& result)
{
    if (!m_UserCheck) return;
    m_UserCheck = false;
    m_CheckResult = result;
}

void AppUpdate::request()
{
    QNetworkRequest request(QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(kRepo)));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PhaseDesk/" VERSION_STR));
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setTransferTimeout(15000);

    m_Checking = true;
    QNetworkReply* reply = nam()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] { checked(reply); });
}

void AppUpdate::checked(QNetworkReply* reply)
{
    reply->deleteLater();
    m_Checking = false;

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QSettings settings;
    if (status == 404) {
        // No release published yet.
        settings.setValue(kLastCheck, QDateTime::currentDateTimeUtc());
        qInfo() << "Update check: no release yet";
        finishUserCheck(tr("No Phase Desk release is published yet."));
        emit changed();
        return;
    }
    if (reply->error() != QNetworkReply::NoError || status != 200) {
        // Tried again at the next start or the next hourly tick.
        qInfo() << "Update check failed:" << status << reply->errorString();
        finishUserCheck(status == 403 || status == 429
                            ? tr("GitHub answers no more questions from this network right now. Try again in an hour.")
                            : tr("Could not reach GitHub. Check the internet connection and try again."));
        emit changed();
        return;
    }

    const QJsonObject release = QJsonDocument::fromJson(reply->readAll()).object();
    const QString tag = release.value(QStringLiteral("tag_name")).toString();
    const QString version = tag.startsWith(QLatin1Char('v')) ? tag.mid(1) : tag;
    static const QRegularExpression plainTag(QStringLiteral("^v?[0-9]+(\\.[0-9]+){1,3}$"));
    if (release.value(QStringLiteral("draft")).toBool() || release.value(QStringLiteral("prerelease")).toBool() ||
            !plainTag.match(tag).hasMatch()) {
        qInfo() << "Update check: ignored an unexpected answer";
        finishUserCheck(tr("GitHub gave an unexpected answer. Try again later."));
        emit changed();
        return;
    }

    // Phase Desk Setup in this release, with GitHub's SHA-256 of it ("sha256:<hex>").
    QString setupUrl, setupSha;
    for (const QJsonValue& value : release.value(QStringLiteral("assets")).toArray()) {
        const QJsonObject asset = value.toObject();
        const QString name = asset.value(QStringLiteral("name")).toString();
        if (name != QStringLiteral("Phase-Desk-Setup-%1.exe").arg(version) && name != QStringLiteral("Phase-Desk-Setup.exe")) continue;
        if (asset.value(QStringLiteral("state")).toString() != QStringLiteral("uploaded")) continue;
        setupUrl = asset.value(QStringLiteral("browser_download_url")).toString();
        setupSha = asset.value(QStringLiteral("digest")).toString().remove(QStringLiteral("sha256:")).toLower();
    }

    settings.setValue(kLastCheck, QDateTime::currentDateTimeUtc());
    settings.setValue(kLatest, version);
    settings.setValue(kLatestTag, tag);
    settings.setValue(kSetupUrl, setupUrl);
    settings.setValue(kSetupSha, setupSha);
    qInfo() << "Update check: newest release" << version << (isNewer(version) ? "(newer than this app)" : "");
    if (m_UserCheck) {
        if (isNewer(version)) {
            // Asked for: offer it again even if it was set aside earlier.
            m_Dismissed = false;
            if (settings.value(kIgnored).toString() == version) settings.remove(kIgnored);
            finishUserCheck(tr("Phase Desk %1 is available: Update Now is on the Computers page.").arg(version));
        } else {
            finishUserCheck(tr("Phase Desk is up to date (%1).").arg(QStringLiteral(VERSION_STR)));
        }
    }
    emit changed();
}

void AppUpdate::install()
{
    if (m_Busy || available().isEmpty()) return;
#ifdef Q_OS_WIN
    if (installedBySetup()) {
        installWindows();
        return;
    }
#endif
#ifdef Q_OS_LINUX
    if (QFile::exists(QStringLiteral("/.flatpak-info"))) {
        installFlatpak();
        return;
    }
#endif
    openDownload();
}

void AppUpdate::installWindows()
{
#ifdef Q_OS_WIN
    QSettings settings;
    const QString version = available();
    const QString url = settings.value(kSetupUrl).toString();
    const QString sha = settings.value(kSetupSha).toString();
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
    if (!url.startsWith(QStringLiteral("https://github.com/%1/releases/download/").arg(kRepo)) || !hex.match(sha).hasMatch()) {
        // A release without Phase Desk Setup: the page has the files.
        openDownload();
        return;
    }

    const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                             .filePath(QStringLiteral("Phase-Desk-Setup-%1.exe").arg(version));
    m_File = new QFile(path, this);
    if (!m_File->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setStatus(tr("The update could not be saved: %1").arg(m_File->errorString()), false);
        m_File->deleteLater();
        m_File = nullptr;
        return;
    }
    m_Hash.reset();

    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PhaseDesk/" VERSION_STR));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(60000);
    m_Download = nam()->get(request);
    setStatus(tr("Downloading the update…"), true);

    connect(m_Download, &QNetworkReply::readyRead, this, [this] {
        const QByteArray data = m_Download->readAll();
        m_Hash.addData(data);
        m_File->write(data);
    });
    connect(m_Download, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (total > 0) setStatus(tr("Downloading the update… %1%").arg(received * 100 / total), true);
    });
    connect(m_Download, &QNetworkReply::finished, this, [this, path, sha] {
        QNetworkReply* reply = m_Download;
        m_Download = nullptr;
        reply->deleteLater();
        const QByteArray rest = reply->readAll();
        m_Hash.addData(rest);
        m_File->write(rest);
        const bool written = m_File->flush() && m_File->error() == QFileDevice::NoError;
        m_File->close();
        m_File->deleteLater();
        m_File = nullptr;

        if (reply->error() != QNetworkReply::NoError || !written) {
            qWarning() << "Update: download failed:" << reply->errorString();
            QFile::remove(path);
            setStatus(tr("The download failed. Is this computer online?"), false);
            return;
        }
        if (QString::fromLatin1(m_Hash.result().toHex()) != sha) {
            qWarning() << "Update: the download's SHA-256 does not match the release";
            QFile::remove(path);
            setStatus(tr("The download was damaged. Nothing was changed."), false);
            return;
        }

        setStatus(tr("Installing… Windows asks for permission."), true);
        const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
        SHELLEXECUTEINFOW info = {};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOASYNC;
        info.lpVerb = L"runas";
        info.lpFile = file.c_str();
        info.lpParameters = L"/S /UPDATE=client";
        info.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&info)) {
            QFile::remove(path);
            setStatus(tr("The update was canceled."), false);
            return;
        }
        // Setup waits for this app to close, updates it and opens it again.
        qInfo() << "Update: Phase Desk Setup is installing; closing";
        QTimer::singleShot(300, qApp, &QCoreApplication::quit);
    });
#endif
}

void AppUpdate::installFlatpak()
{
#ifdef Q_OS_LINUX
    QDBusMessage create = QDBusMessage::createMethodCall(kPortal, kPortalPath, kPortal, QStringLiteral("CreateUpdateMonitor"));
    create << QVariantMap();
    const QDBusReply<QDBusObjectPath> monitor = QDBusConnection::sessionBus().call(create, QDBus::Block, 10000);
    if (!monitor.isValid()) {
        qWarning() << "Update: no Flatpak update monitor:" << monitor.error().message();
        setStatus(tr("This copy of Phase Desk can't update itself. Get the new version from the release page."), false);
        return;
    }
    const QString path = monitor.value().path();
    QDBusConnection::sessionBus().connect(kPortal, path, kMonitorFace, QStringLiteral("Progress"),
                                          this, SLOT(flatpakProgress(QVariantMap)));
    QDBusMessage update = QDBusMessage::createMethodCall(kPortal, path, kMonitorFace, QStringLiteral("Update"));
    update << QString() << QVariantMap();
    QDBusConnection::sessionBus().asyncCall(update);
    setStatus(tr("Updating Phase Desk…"), true);
#endif
}

void AppUpdate::flatpakProgress(const QVariantMap& info)
{
#ifdef Q_OS_LINUX
    // status: 0 running, 1 nothing to update, 2 done, 3 failed.
    const uint status = info.value(QStringLiteral("status")).toUInt();
    if (status == 0) {
        const uint progress = info.value(QStringLiteral("progress")).toUInt();
        setStatus(tr("Updating Phase Desk… %1%").arg(progress), true);
        return;
    }
    if (status == 1) {
        setStatus(tr("No newer version was found where this copy of Phase Desk gets its updates."), false);
        return;
    }
    if (status == 3) {
        qWarning() << "Update: Flatpak update failed:" << info.value(QStringLiteral("error")).toString()
                   << info.value(QStringLiteral("error_message")).toString();
        // Flatpak lets an app update itself only while the new version asks for no further
        // permission; the system's own updater may install it.
        if (info.value(QStringLiteral("error")).toString().endsWith(QLatin1String("NotSupported"))) {
            setStatus(tr("This version needs a new permission, so your system has to install it. "
                         "Update Phase Desk in your software center, or run: flatpak update local.phasedesk.PhaseDesk"), false);
            return;
        }
        setStatus(tr("The update failed: %1").arg(info.value(QStringLiteral("error_message")).toString()), false);
        return;
    }

    // Updated: start the new version (it waits for this one to close), then close.
    QDBusArgument argv;
    argv.beginArray(QMetaType::fromType<QByteArray>());
    argv << bytes(QStringLiteral("phase-desk"));
    argv.endArray();
    QDBusArgument fds;
    fds.beginMap(QMetaType::fromType<uint>(), QMetaType::fromType<QDBusUnixFileDescriptor>());
    fds.endMap();
    QDBusArgument env;
    env.beginMap(QMetaType::fromType<QString>(), QMetaType::fromType<QString>());
    env.beginMapEntry();
    env << QStringLiteral("PD_AFTER_UPDATE") << QStringLiteral("1");
    env.endMapEntry();
    // On the same display as this one.
    if (qEnvironmentVariableIsSet("WAYLAND_DISPLAY")) {
        env.beginMapEntry();
        env << QStringLiteral("WAYLAND_DISPLAY") << qEnvironmentVariable("WAYLAND_DISPLAY");
        env.endMapEntry();
    }
    env.endMap();
    QDBusMessage spawn = QDBusMessage::createMethodCall(kPortal, kPortalPath, kPortal, QStringLiteral("Spawn"));
    spawn << bytes(QDir::homePath()) << QVariant::fromValue(argv) << QVariant::fromValue(fds)
          << QVariant::fromValue(env) << kSpawnLatestVersion << QVariantMap();
    const QDBusMessage answer = QDBusConnection::sessionBus().call(spawn, QDBus::Block, 10000);
    if (answer.type() == QDBusMessage::ErrorMessage) {
        qWarning() << "Update: the new version could not be started:" << answer.errorMessage();
        setStatus(tr("Phase Desk is updated. Close it and open it again to use the new version."), false);
        return;
    }
    qInfo() << "Update: Flatpak updated; the new version is starting";
    QTimer::singleShot(300, qApp, &QCoreApplication::quit);
#else
    Q_UNUSED(info);
#endif
}

void AppUpdate::openDownload()
{
    const QString tag = QSettings().value(kLatestTag).toString();
    const QString page = tag.isEmpty() ? QStringLiteral("https://github.com/%1/releases/latest").arg(kRepo)
                                       : QStringLiteral("https://github.com/%1/releases/tag/%2").arg(kRepo, tag);
    QDesktopServices::openUrl(QUrl(page));
}

void AppUpdate::ignore()
{
    QSettings().setValue(kIgnored, QSettings().value(kLatest).toString());
    emit changed();
}

void AppUpdate::dismiss()
{
    m_Dismissed = true;
    emit changed();
}

void AppUpdate::removeOldDownloads()
{
#ifdef Q_OS_WIN
    // Phase Desk Setup files an earlier update downloaded, for this version or an older one
    // (Setup can't delete itself while it runs). A newer one may be about to run: kept.
    const QDir temp(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
    static const QRegularExpression name(QStringLiteral("^Phase-Desk-Setup-([0-9]+(\\.[0-9]+){1,3})\\.exe$"),
                                         QRegularExpression::CaseInsensitiveOption);
    for (const QString& file : temp.entryList({QStringLiteral("Phase-Desk-Setup-*.exe")}, QDir::Files)) {
        const auto match = name.match(file);
        if (match.hasMatch() && !isNewer(match.captured(1))) QFile::remove(temp.filePath(file));
    }
#endif
}
