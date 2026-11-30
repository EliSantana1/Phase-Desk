#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

/**
 * What the launch screen says about the launch, in one place.
 *
 * <p>QML draws the launch screen; this class is what it reads: a title for where the launch
 * is, and the stage for the bar under it. The wording is English here rather than qsTr in QML
 * because it is composed alongside the state that produces it.</p>
 */
class LaunchCurtain : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QString title READ title NOTIFY changed)

    /**
     * Where the launch is, for the bar under the title (7.0.0): 0 Connect, 1 Start, 2 done.
     * Only ever moves forward.
     */
    Q_PROPERTY(int     stage READ stage NOTIFY changed)

public:
    explicit LaunchCurtain(QObject* parent = nullptr);

    QString title() const { return m_Title; }
    int     stage() const { return m_Stage; }

    /** The launch is starting. Called once, before anything else. */
    void begin();

    /**
     * The box art, which only QML knows: it comes from the app model, and NvApp itself
     * carries no artwork. Only logged: the launch screen draws the cover itself.
     */
    Q_INVOKABLE void setCover(const QUrl& coverUrl);

    /** The host is being asked to start (or resume) the app: Connect is over, Start begins. */
    void onLaunchRequested(bool resume);

    /** The stream is up: the launch is over, both segments are done. */
    void onStreamStarted();

signals:
    void changed();

private:
    void advanceTo(int stage);

    QString m_Title;
    int     m_Stage = 0;
};
