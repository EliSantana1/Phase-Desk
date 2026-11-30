#include "appupdate.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>
#include <QtDebug>

namespace {

// Where Phase Desk is released. The release tags are "v<version>".
const QString kRepo = QStringLiteral("EliSantana1/Phase-Desk");

const QString kEnabled   = QStringLiteral("update/check");
const QString kLastCheck = QStringLiteral("update/lastCheck");   // UTC time of the last answer
const QString kLatest    = QStringLiteral("update/latest");      // newest release, "0.2.0"
const QString kLatestTag = QStringLiteral("update/latestTag");   // its tag, "v0.2.0"
const QString kIgnored   = QStringLiteral("update/ignored");     // "Ignore This Version"

// "Once a day", with slack so an app started at about the same time every day still checks daily.
constexpr qint64 kIntervalSecs = 20 * 60 * 60;

bool isNewer(const QString& version)
{
    const QVersionNumber latest = QVersionNumber::fromString(version);
    return !latest.isNull() && latest > QVersionNumber::fromString(QStringLiteral(VERSION_STR));
}

}

AppUpdate* AppUpdate::get(QQmlEngine*)
{
    static AppUpdate* instance = new AppUpdate();
    return instance;
}

AppUpdate::AppUpdate(QObject* parent)
    : QObject(parent)
{
    // An app left open for days still hears about a release; check() itself keeps it to one
    // request a day.
    m_Timer = new QTimer(this);
    m_Timer->setInterval(60 * 60 * 1000);
    connect(m_Timer, &QTimer::timeout, this, &AppUpdate::check);
    m_Timer->start();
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

void AppUpdate::check()
{
    // The QML self-test loads every page offline; it must not reach the network.
    if (!enabled() || m_Busy || qEnvironmentVariableIsSet("PD_QML_SELFTEST")) return;

    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QDateTime last = QSettings().value(kLastCheck).toDateTime();
    if (last.isValid() && last <= now && last.secsTo(now) < kIntervalSecs) return;

    if (!m_Nam) m_Nam = new QNetworkAccessManager(this);
    QNetworkRequest request(QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(kRepo)));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PhaseDesk/" VERSION_STR));
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setTransferTimeout(15000);

    m_Busy = true;
    QNetworkReply* reply = m_Nam->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] { finished(reply); });
}

void AppUpdate::finished(QNetworkReply* reply)
{
    reply->deleteLater();
    m_Busy = false;

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QSettings settings;
    if (status == 404) {
        // No release published yet.
        settings.setValue(kLastCheck, QDateTime::currentDateTimeUtc());
        qInfo() << "Update check: no release yet";
        return;
    }
    if (reply->error() != QNetworkReply::NoError || status != 200) {
        // Tried again at the next start or the next hourly tick.
        qInfo() << "Update check failed:" << status << reply->errorString();
        return;
    }

    const QJsonObject release = QJsonDocument::fromJson(reply->readAll()).object();
    const QString tag = release.value(QStringLiteral("tag_name")).toString();
    const QString version = tag.startsWith(QLatin1Char('v')) ? tag.mid(1) : tag;
    static const QRegularExpression plainTag(QStringLiteral("^v?[0-9]+(\\.[0-9]+){1,3}$"));
    if (release.value(QStringLiteral("draft")).toBool() || release.value(QStringLiteral("prerelease")).toBool() ||
            !plainTag.match(tag).hasMatch()) {
        qInfo() << "Update check: ignored an unexpected answer";
        return;
    }

    settings.setValue(kLastCheck, QDateTime::currentDateTimeUtc());
    settings.setValue(kLatest, version);
    settings.setValue(kLatestTag, tag);
    qInfo() << "Update check: newest release" << version << (isNewer(version) ? "(newer than this app)" : "");
    emit changed();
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
