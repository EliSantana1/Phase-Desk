#pragma once

#include "backend/boxartmanager.h"
#include "backend/computermanager.h"
#include "streaming/session.h"

#include <QAbstractListModel>
#include <QHash>
#include <QStringList>
#include <QVariant>
#include <QVector>

class AppModel : public QAbstractListModel
{
    Q_OBJECT

    /**
     * Which part of the host's list the rows show (5.9.0): "games", "apps", "all" (6.1.0 —
     * everything but the host controls, see isAllCategory()), or
     * "" for the whole list unfiltered. Empty by default, so every model built before the tabs
     * existed — the unlock flow looking for Desktop, the host stage — still sees everything.
     * ⚠️ "all" is NOT "": the ALL tab leaves out the 2.0 host controls.
     */
    Q_PROPERTY(QString category READ category WRITE setCategory NOTIFY categoryChanged)
    /// How many entries each tab would show, hidden ones filtered exactly as the rows are.
    Q_PROPERTY(int gamesCount READ gamesCount NOTIFY countsChanged)
    Q_PROPERTY(int appsCount READ appsCount NOTIFY countsChanged)
    Q_PROPERTY(int allCount READ allCount NOTIFY countsChanged)
    /**
     * This client holds a Remote Monitor the server kept after its stream ended. The 2.0
     * servers then send only Resume and Disconnect Monitor, which is the whole app list — so
     * the host page opens on APPS, where those two are.
     */
    Q_PROPERTY(bool remoteMonitorActive READ remoteMonitorActive NOTIFY countsChanged)

    enum Roles
    {
        NameRole = Qt::UserRole,
        RunningRole,
        BoxArtRole,
        HiddenRole,
        AppIdRole,
        DirectLaunchRole,
        AppCollectorGameRole,
        OverriddenRole,
        SectionRole,
        IsAppRole,
        ControlRole,
        PinnedRole,
        MovableRole,
    };

public:
    explicit AppModel(QObject *parent = nullptr);

    QString category() const { return m_Category; }
    void setCategory(const QString& category);
    int gamesCount() const { return m_GamesCount; }
    int appsCount() const { return m_AppsCount; }
    int allCount() const { return m_AllCount; }
    bool remoteMonitorActive() const { return m_RemoteMonitorActive; }

    // Must be called before any QAbstractListModel functions
    // Moonlight's form. Phase Desk's screens name a PC by its row, so only that one is callable from QML.
    void initialize(ComputerManager* computerManager, QString computerUuid, bool showHiddenGames);
    // Phase Desk's screens name the computer by its row.
    Q_INVOKABLE void initialize(ComputerManager* computerManager, int computerIndex, bool showHiddenGames);

    Q_INVOKABLE Session* createSessionForApp(int appIndex);

    // Index of a visible app by name, or -1. Used by the remote-unlock flow to find the
    // Desktop app, which is the only thing worth launching on a host where nobody has
    // logged in yet.
    Q_INVOKABLE int indexOfAppNamed(const QString& name) const;
    // The name the host gives one of its controls ("remoteMonitor", see hostControlName()),
    // spaces and all; empty when the host does not offer it now.
    Q_INVOKABLE QString hostControlAppName(const QString& control) const;

    Q_INVOKABLE int getRunningAppId();

    Q_INVOKABLE QString getRunningAppName();

    Q_INVOKABLE void quitRunningApp();

    // setAppHidden() and setAppDirectLaunch() were removed in 7.0.0: Moonlight's, with no caller
    // left in StreamLight. The two flags they set are still read from the store, so a game hidden
    // or marked for direct launch by an old build keeps behaving as it did.

    QVariant data(const QModelIndex &index, int role) const override;

    int rowCount(const QModelIndex &parent) const override;

    virtual QHash<int, QByteArray> roleNames() const override;

private slots:
    void handleComputerStateChanged(QSharedPointer<NvComputer> computer);

    void handleBoxArtLoaded(QSharedPointer<NvComputer> computer, NvApp app, QUrl image);

signals:
    void computerLost();
    void categoryChanged();
    void countsChanged();

private:
    void updateAppList(QVector<NvApp> newList);

    /// Does this app belong in the current tab? Always true with no category set.
    bool matchesCategory(const NvApp& app) const;

    /// Does this app's title match the search? Always true with no search set.

    /// APPS rather than GAMES: the user's choice when there is one, isAppsCategory() otherwise.
    /// ⚠️ Use this, never isAppsCategory() directly, anywhere in the model.
    bool isApp(const NvApp& app) const;

    /// Rebuilds m_VisibleApps for the current tab and sorts it, as one model reset.
    void rebuildVisibleApps();

    /// Re-reads the pinned names into m_Pinned — empty on the APPS tab, where the running-game
    /// copy carries the game's own title and must not be promoted. Called wherever the list is
    /// sorted, so the sort and the section/role answers work from one copy.
    void reloadPinned();

    /// Pinned, as the rows are drawn: a game on the GAMES tab whose name is in m_Pinned.
    bool isPinnedApp(const NvApp& app) const;

    /// Recounts both tabs and the retained-monitor flag; emits countsChanged when any moved.
    void updateCounts();

    /// Puts m_VisibleApps into the order appSortOrder() describes. Returns true when the
    /// order actually moved (and the model was reset), false when it was already right.
    bool sortVisibleApps();

    QVector<NvApp> getVisibleApps(const QVector<NvApp>& appList);

    bool isAppCurrentlyVisible(const NvApp& app);

    QSharedPointer<NvComputer> m_Computer;
    BoxArtManager m_BoxArtManager;
    ComputerManager* m_ComputerManager = nullptr;
    QVector<NvApp> m_VisibleApps, m_AllApps;
    int m_CurrentGameId;
    bool m_ShowHiddenGames;

    QString m_Category;
    int m_GamesCount = 0;
    int m_AppsCount = 0;
    int m_AllCount = 0;
    bool m_RemoteMonitorActive = false;

    // Normalised pinned names for this host, cached because data() asks per row, per
    // repaint. Reloaded by reloadPinned() at every sort.
    QSet<QString> m_Pinned;

    // The user's GAMES / APPS moves for this host (normalised name → under APPS), read at
    // initialize() and after every move; only this model writes them.
    QHash<QString, bool> m_CategoryOverrides;
};
