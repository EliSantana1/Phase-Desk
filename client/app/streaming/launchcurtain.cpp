#include "launchcurtain.h"

#include <QDebug>

LaunchCurtain::LaunchCurtain(QObject* parent)
    : QObject(parent)
{
}

void LaunchCurtain::setCover(const QUrl& coverUrl)
{
    // Only a diagnostic: the cover is drawn from StreamSegue's own boxArt.
    //
    // Says whether the artwork arrived at all, and whether it was a real file or the
    // placeholder the model hands back while a cover is still downloading. Without this,
    // "the launch screen has no picture" has two different causes that look identical.
    qInfo().nospace() << "Launch curtain: cover " << coverUrl.toString()
                      << (coverUrl.isLocalFile() ? " [local]" : " [not a local file]");
}

void LaunchCurtain::begin()
{
    m_Stage = 0;
    // The app's name is the heading right above this, so the title only says what is
    // happening to it.
    m_Title = QStringLiteral("Starting up");
    emit changed();
}

void LaunchCurtain::onLaunchRequested(bool resume)
{
    advanceTo(1);
    // Only a new launch gets a new title. A resume rejoins what is already running, and its
    // own word is the screen's heading ("Resuming").
    if (!resume) {
        m_Title = QStringLiteral("Launching on host");
    }
    emit changed();
}

void LaunchCurtain::onStreamStarted()
{
    advanceTo(2);
    emit changed();
}

void LaunchCurtain::advanceTo(int stage)
{
    if (stage > m_Stage) m_Stage = stage;
}
