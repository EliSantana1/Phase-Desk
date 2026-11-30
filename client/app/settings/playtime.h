#pragma once

// What the client keeps per host for the host page (StreamLight 6.0.0 and 6.1.0): the games
// pinned on a host, and the entries moved by hand between GAMES and APPS.
//
// Play time itself is not recorded. The store keeps the "playtime/<host uuid>" node that
// older versions wrote, so their pins and moves still apply, and forgetHost() removes the node
// whole — including any play time an older version left there.
//
// ── The key ──────────────────────────────────────────────────────────────────────────────
// Entries are keyed by host uuid + the *name* of the game, not by app id: the name is what
// survives a reinstall or an app list rebuilt with new ids. The uuid, and NOT
// NvComputer::storageKey(), so a Tailscale clone shares the lists of the LAN tile it was
// cloned from — it is the same PC reached by another road.

#include <QHash>
#include <QSet>
#include <QString>

class PlaytimeManager
{
public:
    static PlaytimeManager* get();

    /**
     * The games the user pinned on this host, which the host page lists under PINNED. One value
     * per host holding the readable names, read whole on every sort.
     */
    /// Normalised names (normaliseGameName) — the form appSortOrder() looks them up in.
    QSet<QString> pinnedOn(const QString& hostUuid) const;

    /**
     * The entries the user moved to the other tab on this host, which win over the automatic
     * GAMES / APPS split (isAppsCategory() in nvapp.h). Only a departure from the automatic
     * answer is stored.
     */
    /// Normalised name → true when the user put it under APPS, false when under GAMES.
    QHash<QString, bool> categoryOverridesOn(const QString& hostUuid) const;

    /**
     * Drops everything stored for a host. Same reasoning as AppSettingsManager::forgetHost:
     * keyed by uuid, so once the host is gone nothing can reach it again.
     */
    void forgetHost(const QString& hostUuid);

private:
    PlaytimeManager() = default;

    static QString hostGroup(const QString& hostUuid);
};
