#pragma once

#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;
class QQmlEngine;
class QTimer;

// Update notice. At most once a day it asks GitHub for the newest Phase Desk release
// (api.github.com, .../releases/latest). When that release is newer than this app, the
// Computers page offers it: Download (opens the release page), Ignore This Version, Not Now.
// The request carries nothing about the user or their computers, and Settings → About can
// turn the check off. Saved under [update] in the app's settings.
class AppUpdate : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(QString available READ available NOTIFY changed)

public:
    static AppUpdate* get(QQmlEngine* engine = nullptr);

    bool enabled() const;
    void setEnabled(bool on);

    // The newer version to offer ("0.2.0"), or "" when there is none to show.
    QString available() const;

    // Asks GitHub when the last answer is a day old (or there is none yet).
    Q_INVOKABLE void check();
    Q_INVOKABLE void openDownload();
    Q_INVOKABLE void ignore();
    Q_INVOKABLE void dismiss();

signals:
    void changed();

private:
    explicit AppUpdate(QObject* parent = nullptr);
    void finished(QNetworkReply* reply);

    QNetworkAccessManager* m_Nam = nullptr;
    QTimer* m_Timer = nullptr;
    bool m_Busy = false;
    bool m_Dismissed = false;
};
