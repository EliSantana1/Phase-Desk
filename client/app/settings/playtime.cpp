#include "settings/playtime.h"
#include "backend/nvapp.h"

#include <QSettings>
#include <QStringList>

#define PLAYTIME_PREFIX "playtime/"

// The games pinned on this host (6.0.0), as a list of readable names in the host node.
#define SER_PINNED      "pinned"

// Entries moved by hand to the other tab (6.1.0), one list of readable names per direction.
#define SER_ASAPPS      "movedToApps"
#define SER_ASGAMES     "movedToGames"

PlaytimeManager* PlaytimeManager::get()
{
    static PlaytimeManager instance;
    return &instance;
}

QString PlaytimeManager::hostGroup(const QString& hostUuid)
{
    return QStringLiteral(PLAYTIME_PREFIX) + hostUuid;
}

QSet<QString> PlaytimeManager::pinnedOn(const QString& hostUuid) const
{
    QSet<QString> out;
    if (hostUuid.isEmpty())
        return out;

    QSettings settings;
    settings.beginGroup(hostGroup(hostUuid));
    const QStringList names = settings.value(QStringLiteral(SER_PINNED)).toStringList();
    settings.endGroup();

    for (const QString& name : names) {
        if (!name.isEmpty())
            out.insert(normaliseGameName(name));
    }
    return out;
}

QHash<QString, bool> PlaytimeManager::categoryOverridesOn(const QString& hostUuid) const
{
    QHash<QString, bool> out;
    if (hostUuid.isEmpty())
        return out;

    QSettings settings;
    settings.beginGroup(hostGroup(hostUuid));
    const QStringList asGames = settings.value(QStringLiteral(SER_ASGAMES)).toStringList();
    const QStringList asApps  = settings.value(QStringLiteral(SER_ASAPPS)).toStringList();
    settings.endGroup();

    for (const QString& name : asGames) {
        if (!name.isEmpty())
            out.insert(normaliseGameName(name), false);
    }
    for (const QString& name : asApps) {
        if (!name.isEmpty())
            out.insert(normaliseGameName(name), true);
    }
    return out;
}

void PlaytimeManager::forgetHost(const QString& hostUuid)
{
    if (hostUuid.isEmpty())
        return;

    QSettings settings;
    settings.remove(hostGroup(hostUuid));
}
