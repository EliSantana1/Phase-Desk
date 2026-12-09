#pragma once

#include <QCryptographicHash>
#include <QObject>
#include <QString>
#include <QVariantMap>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;
class QQmlEngine;
class QTimer;

// Updates. About once an hour the app asks GitHub for the newest Phase Desk release
// (api.github.com, .../releases/latest). When it is newer than this app, the Computers page
// offers it: Update Now, Ignore This Version, Not Now.
// Update Now installs it from inside the app:
//  - Windows: downloads Phase Desk Setup from the release, checks its SHA-256 against GitHub's
//    digest and runs it ("/S /UPDATE=client"; Windows asks for permission). Setup waits for
//    this app to close, updates it and opens it again.
//  - Linux (Flatpak): asks the Flatpak portal to update the app from its update source (the
//    Phase Desk Flatpak repository, signed), then starts the new version.
// Elsewhere (a build not installed by Setup or Flatpak) it opens the release page instead.
// Settings → About has Check Now (asks right away) and can turn the automatic check off.
// The requests carry nothing about the user or their computers. Saved under [update] in the app's settings.
class AppUpdate : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(QString available READ available NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString checkResult READ checkResult NOTIFY changed)
    Q_PROPERTY(bool checking READ checking NOTIFY changed)

public:
    static AppUpdate* get(QQmlEngine* engine = nullptr);

    bool enabled() const;
    void setEnabled(bool on);

    // The newer version to offer ("0.2.0"), or "" when there is none to show.
    QString available() const;

    // What the update is doing, for the notice: "" or a short sentence.
    QString status() const { return m_Status; }
    bool busy() const { return m_Busy; }

    // Check Now: what the last asked-for check found ("" before one), and whether it runs.
    QString checkResult() const { return m_CheckResult; }
    bool checking() const { return m_Checking; }

    // Asks GitHub when the last answer is about an hour old (or there is none yet).
    Q_INVOKABLE void check();
    // Asks GitHub right away (Settings → About → Check Now), and shows the newer version again
    // if it was set aside with Not Now or Ignore This Version.
    Q_INVOKABLE void checkNow();
    Q_INVOKABLE void install();
    Q_INVOKABLE void openDownload();
    Q_INVOKABLE void ignore();
    Q_INVOKABLE void dismiss();

signals:
    void changed();

private slots:
    void flatpakProgress(const QVariantMap& info);

private:
    explicit AppUpdate(QObject* parent = nullptr);
    void checked(QNetworkReply* reply);
    void request();
    void finishUserCheck(const QString& result);
    void setStatus(const QString& status, bool busy);
    QNetworkAccessManager* nam();
    void installWindows();
    void installFlatpak();
    void removeOldDownloads();

    QNetworkAccessManager* m_Nam = nullptr;
    QTimer* m_Timer = nullptr;
    bool m_Checking = false;
    bool m_UserCheck = false;
    QString m_CheckResult;
    bool m_Dismissed = false;
    bool m_Busy = false;
    QString m_Status;

    // Windows download in progress.
    QNetworkReply* m_Download = nullptr;
    QFile* m_File = nullptr;
    QCryptographicHash m_Hash { QCryptographicHash::Sha256 };
};
