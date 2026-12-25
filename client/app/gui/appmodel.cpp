#include "appmodel.h"

#include "settings/appsettings.h"
#include "settings/playtime.h"
#include "settings/streamingpreferences.h"
#include <utility>

AppModel::AppModel(QObject *parent)
    : QAbstractListModel(parent)
{
    connect(&m_BoxArtManager, &BoxArtManager::boxArtLoadComplete,
            this, &AppModel::handleBoxArtLoaded);
}

void AppModel::initialize(ComputerManager* computerManager, int computerIndex, bool showHiddenGames)
{
    // The row of ComputerModel, which lists getComputers() in the same order.
    const QVector<QSharedPointer<NvComputer>> computers = computerManager->getComputers();
    Q_ASSERT(computerIndex >= 0 && computerIndex < computers.count());
    initialize(computerManager,
               computerIndex >= 0 && computerIndex < computers.count() ? computers[computerIndex]->uuid : QString(),
               showHiddenGames);
}

void AppModel::initialize(ComputerManager* computerManager, QString computerUuid, bool showHiddenGames)
{
    // Re-initialising is legitimate (the unlock flow reuses one model across wakes) and used
    // to stack a second connection on top of the first, so every state change was handled
    // twice. AppsScreen never hit it because it builds a fresh model each time.
    if (m_ComputerManager != nullptr) {
        disconnect(m_ComputerManager, &ComputerManager::computerStateChanged,
                   this, &AppModel::handleComputerStateChanged);
    }

    m_ComputerManager = computerManager;
    m_Computer.clear();
    m_CurrentGameId = 0;
    m_ShowHiddenGames = showHiddenGames;
    connect(m_ComputerManager, &ComputerManager::computerStateChanged,
            this, &AppModel::handleComputerStateChanged);

    const QVector<QSharedPointer<NvComputer>> computers = m_ComputerManager->getComputers();
    for (const QSharedPointer<NvComputer>& computer : computers) {
        if (computer->uuid == computerUuid) {
            m_Computer = computer;
            break;
        }
    }

    Q_ASSERT(!m_Computer.isNull());
    if (m_Computer.isNull()) {
        return;
    }

    m_CategoryOverrides = PlaytimeManager::get()->categoryOverridesOn(m_Computer->uuid);

    QVector<NvApp> appList;
    {
        QReadLocker lock(&m_Computer->lock);
        m_CurrentGameId = m_Computer->currentGameId;
        appList = m_Computer->appList;
    }

    updateAppList(appList);
}

int AppModel::getRunningAppId()
{
    return m_CurrentGameId;
}

QString AppModel::getRunningAppName()
{
    if (m_CurrentGameId != 0) {
        for (int i = 0; i < m_AllApps.count(); i++) {
            if (m_AllApps[i].id == m_CurrentGameId) {
                return m_AllApps[i].name;
            }
        }
    }

    return nullptr;
}

int AppModel::indexOfAppNamed(const QString& name) const
{
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        if (m_VisibleApps.at(i).name.compare(name, Qt::CaseInsensitive) == 0) {
            return i;
        }
    }
    return -1;
}

QString AppModel::hostControlAppName(const QString& control) const
{
    for (const NvApp& app : std::as_const(m_AllApps)) {
        if (hostControlName(hostControlKind(app.id, app.uuid, app.name)) == control) {
            return app.name;
        }
    }
    return QString();
}

void AppModel::setCategory(const QString& category)
{
    if (category == m_Category) {
        return;
    }
    m_Category = category;
    rebuildVisibleApps();
    emit categoryChanged();
}

void AppModel::rebuildVisibleApps()
{
    // A reset, and the visible list rebuilt from scratch: switching tabs replaces every row,
    // and getVisibleApps() keeps a hidden app only while it is already on screen, which after
    // a switch it never is.
    reloadPinned();
    const QSet<QString>& pinned = m_Pinned;
    beginResetModel();
    m_VisibleApps.clear();
    QVector<NvApp> visible = getVisibleApps(m_AllApps);
    std::stable_sort(visible.begin(), visible.end(), [&pinned](const NvApp& a, const NvApp& b) {
        int oa = appSortOrder(a.name, pinned), ob = appSortOrder(b.name, pinned);
        if (oa != ob) return oa < ob;
        return a.name.toLower() < b.name.toLower();
    });
    m_VisibleApps = visible;
    endResetModel();
}

bool AppModel::matchesCategory(const NvApp& app) const
{
    if (m_Category.isEmpty()) {
        return true;
    }
    if (m_Category == QLatin1String("all")) {
        return isAllCategory(app);
    }
    return isApp(app) == (m_Category == QLatin1String("apps"));
}

bool AppModel::isApp(const NvApp& app) const
{
    // The host controls never leave APPS, whatever a stale entry in the store says.
    if (!m_CategoryOverrides.isEmpty() && !isHostControlEntry(app)) {
        auto it = m_CategoryOverrides.constFind(normaliseGameName(app.name));
        if (it != m_CategoryOverrides.constEnd())
            return *it;
    }
    return isAppsCategory(app);
}

void AppModel::reloadPinned()
{
    // Pins exist for games only, so the APPS tab sorts and draws as if there were none —
    // including a stale pin whose name the running-game copy of a 2.0 server happens to carry.
    if (m_Computer == nullptr || m_Category == QLatin1String("apps")) {
        m_Pinned.clear();
        return;
    }
    m_Pinned = PlaytimeManager::get()->pinnedOn(m_Computer->uuid);

    // A pin on something that now counts as an app — a game moved to APPS by hand (6.1.0) —
    // stays in the store, so moving it back brings the pin back, but it must not reach the
    // sort: on ALL it would be ordered with the pinned games while its row says it is not
    // one, and the PINNED heading would break in two.
    if (!m_Pinned.isEmpty()) {
        for (const NvApp& app : std::as_const(m_AllApps)) {
            if (isApp(app))
                m_Pinned.remove(normaliseGameName(app.name));
        }
    }
}

bool AppModel::isPinnedApp(const NvApp& app) const
{
    return !m_Pinned.isEmpty() && !isApp(app)
           && m_Pinned.contains(normaliseGameName(app.name));
}

void AppModel::updateCounts()
{
    int games = 0, apps = 0, all = 0;
    bool monitor = false;
    for (const NvApp& app : std::as_const(m_AllApps)) {
        if (hostControlKind(app.id, app.uuid, app.name) == HostControl::DisconnectMonitor) {
            monitor = true;
        }
        if (!m_ShowHiddenGames && app.hidden) {
            continue;
        }
        if (isApp(app))          apps++;
        else                     games++;
        if (isAllCategory(app))  all++;
    }

    if (games != m_GamesCount || apps != m_AppsCount || all != m_AllCount
            || monitor != m_RemoteMonitorActive) {
        m_GamesCount = games;
        m_AppsCount = apps;
        m_AllCount = all;
        m_RemoteMonitorActive = monitor;
        emit countsChanged();
    }
}

Session* AppModel::createSessionForApp(int appIndex)
{
    // A real check, not only the Q_ASSERT that used to stand here: that is compiled out of a
    // release build, and at() past the end is then undefined behaviour — the crash lands in
    // whatever the stale row pointed at. Every sibling taking an appIndex guards like this;
    // callers already treat null as "no session".
    if (appIndex < 0 || appIndex >= m_VisibleApps.count()) {
        qWarning() << "createSessionForApp: no app at row" << appIndex
                   << "of" << m_VisibleApps.count();
        return nullptr;
    }
    NvApp app = m_VisibleApps.at(appIndex);

    // Apply this game's per-app overrides on top of a clone of the global
    // preferences (the global object is never mutated). The clone is owned by
    // the Session.
    StreamingPreferences* prefs = AppSettingsManager::get()->buildPrefs(
        StreamingPreferences::get(), m_Computer->uuid, app.id);
    Session* session = new Session(m_Computer, app, prefs);
    prefs->setParent(session);
    return session;
}

int AppModel::rowCount(const QModelIndex &parent) const
{
    // For list models only the root node (an invalid parent) should return the list's size. For all
    // other (valid) parents, rowCount() should return 0 so that it does not become a tree model.
    if (parent.isValid())
        return 0;

    return m_VisibleApps.count();
}

QVariant AppModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return QVariant();

    Q_ASSERT(index.row() >= 0 && index.row() < m_VisibleApps.count());
    NvApp app = m_VisibleApps.at(index.row());

    switch (role)
    {
    case NameRole:
        return app.name;
    case RunningRole:
        return m_CurrentGameId == app.id;
    case BoxArtRole:
        // FIXME: const-correctness
        return const_cast<BoxArtManager&>(m_BoxArtManager).loadBoxArt(m_Computer, app);
    case HiddenRole:
        return app.hidden;
    case AppIdRole:
        return app.id;
    case DirectLaunchRole:
        return app.directLaunch;
    case AppCollectorGameRole:
        return app.isAppCollectorGame;
    case OverriddenRole:
        return AppSettingsManager::get()->hasOverride(m_Computer->uuid, app.id);
    case SectionRole: {
        // What the ListView groups on. Two values, and the sort order guarantees each is one
        // contiguous run: "pinned" first (6.0.0), "all" the rest — so every header is a
        // caption that cannot repeat further down. Answered from the pinned cache.
        if (m_Computer == nullptr)
            return QStringLiteral("all");
        return isPinnedApp(app) ? QStringLiteral("pinned") : QStringLiteral("all");
    }
    case PinnedRole:
        return isPinnedApp(app);
    case IsAppRole:
        return isApp(app);
    case MovableRole:
        return !isHostControlEntry(app);
    case ControlRole:
        return hostControlName(hostControlKind(app.id, app.uuid, app.name));
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> AppModel::roleNames() const
{
    QHash<int, QByteArray> names;

    names[NameRole] = "name";
    names[RunningRole] = "running";
    names[BoxArtRole] = "boxart";
    names[HiddenRole] = "hidden";
    names[AppIdRole] = "appid";
    names[DirectLaunchRole] = "directLaunch";
    names[AppCollectorGameRole] = "appCollectorGame";
    names[OverriddenRole] = "overridden";
    names[SectionRole] = "section";
    names[PinnedRole] = "pinned";
    names[IsAppRole] = "isApp";
    names[ControlRole] = "control";
    names[MovableRole] = "movable";

    return names;
}

void AppModel::quitRunningApp()
{
    m_ComputerManager->quitRunningApp(m_Computer);
}

bool AppModel::isAppCurrentlyVisible(const NvApp& app)
{
    for (const NvApp& visibleApp : std::as_const(m_VisibleApps)) {
        if (app.id == visibleApp.id) {
            return true;
        }
    }

    return false;
}

QVector<NvApp> AppModel::getVisibleApps(const QVector<NvApp>& appList)
{
    QVector<NvApp> visibleApps;

    for (const NvApp& app : appList) {
        // Don't immediately hide games that were previously visible. This
        // allows users to easily uncheck the "Hide App" checkbox if they
        // check it by mistake.
        // The search applies here, not only on a rebuild, so a poll during a search inserts
        // only what matches.
        if (!matchesCategory(app)) {
            continue;
        }
        if (m_ShowHiddenGames || !app.hidden || isAppCurrentlyVisible(app)) {
            visibleApps.append(app);
        }
    }

    return visibleApps;
}

void AppModel::updateAppList(QVector<NvApp> newList)
{
    m_AllApps = newList;

    QVector<NvApp> newVisibleList = getVisibleApps(newList);

    // Process removals and updates first, keeping remaining entries in the
    // relative order of newVisibleList so the insertion pass reproduces its
    // exact ordering (including name ties).
    int lastNewIndex = -1;
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        const NvApp& existingApp = m_VisibleApps.at(i);

        bool found = false;
        for (int j = lastNewIndex + 1; j < newVisibleList.count(); j++) {
            const NvApp& newApp = newVisibleList.at(j);
            if (existingApp.id == newApp.id) {
                // If the sort key changed, remove it here and let the insertion
                // pass re-insert it at its new sorted position.
                if (existingApp.name.toLower() != newApp.name.toLower()) {
                    break;
                }

                // If the data changed, update it in our list
                if (existingApp != newApp) {
                    m_VisibleApps.replace(i, newApp);
                    emit dataChanged(createIndex(i, 0), createIndex(i, 0));
                }

                lastNewIndex = j;
                found = true;
                break;
            }
        }

        if (!found) {
            beginRemoveRows(QModelIndex(), i, i);
            m_VisibleApps.removeAt(i);
            endRemoveRows();
            i--;
        }
    }

    // Read once for the whole pass, exactly as sortAppList() does — same value, same reason.
    reloadPinned();

    // Process additions now
    for (int i = 0; i < newVisibleList.count(); i++) {
        const NvApp& newApp = newVisibleList.at(i);
        if (i >= m_VisibleApps.count() || m_VisibleApps.at(i) != newApp) {
            beginInsertRows(QModelIndex(), i, i);
            m_VisibleApps.insert(i, newApp);
            endInsertRows();
        }
    }

    /*
     * ⚠️ This replaces a `Q_ASSERT(newVisibleList == m_VisibleApps)`, and the change is
     * deliberate rather than a way of silencing it.
     *
     * The assert held because the incoming list was already sorted the same way this loop
     * inserts. That stopped being guaranteed the moment the order started depending on which
     * game was played last: NvComputer::sortAppList() only runs when the app list itself
     * changes, so the model can have re-sorted while the
     * host's copy still carries the old order — and the next poll would hand it back that way.
     *
     * Reconciling is strictly better than asserting: it fixes the order instead of complaining
     * about it in debug builds and doing nothing in release ones. And it costs nothing in the
     * ordinary case, where the list is already in order and sortVisibleApps() returns false
     * without touching the model.
     */
    sortVisibleApps();

    updateCounts();
}

bool AppModel::sortVisibleApps()
{
    if (m_VisibleApps.isEmpty() || m_Computer == nullptr)
        return false;

    reloadPinned();
    const QSet<QString>& pinned = m_Pinned;

    QVector<NvApp> sorted = m_VisibleApps;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [&pinned](const NvApp& a, const NvApp& b) {
        int oa = appSortOrder(a.name, pinned), ob = appSortOrder(b.name, pinned);
        if (oa != ob) return oa < ob;
        return a.name.toLower() < b.name.toLower();
    });

    if (sorted == m_VisibleApps)
        return false;

    // A reset rather than moveRows: the only time this fires is a session ending, which is
    // also the moment the page is being rebuilt around the user anyway.
    beginResetModel();
    m_VisibleApps = sorted;
    endResetModel();
    return true;
}

void AppModel::handleComputerStateChanged(QSharedPointer<NvComputer> computer)
{
    // Ignore updates for computers that aren't ours
    if (computer != m_Computer) {
        return;
    }

    NvComputer::ComputerState state;
    NvComputer::PairState pairState;
    QVector<NvApp> appList;
    int currentGameId;
    {
        QReadLocker lock(&m_Computer->lock);
        state = m_Computer->state;
        pairState = m_Computer->pairState;
        appList = m_Computer->appList;
        currentGameId = m_Computer->currentGameId;
    }

    // If the computer has gone offline or we've been unpaired,
    // signal the UI so we can go back to the PC view.
    if (state == NvComputer::CS_OFFLINE ||
            pairState == NvComputer::PS_NOT_PAIRED) {
        emit computerLost();
        return;
    }

    // First, process additions/removals from the app list. This
    // is required because the new game may now be running, so
    // we can't check that first.
    if (appList != m_AllApps) {
        updateAppList(appList);
    }

    // Finally, process changes to the active app
    if (currentGameId != m_CurrentGameId) {
        int oldGameId = m_CurrentGameId;
        m_CurrentGameId = currentGameId;

        // First, invalidate the running state of newly running game
        for (int i = 0; i < m_VisibleApps.count(); i++) {
            if (m_VisibleApps[i].id == m_CurrentGameId) {
                emit dataChanged(createIndex(i, 0),
                                 createIndex(i, 0),
                                 QVector<int>() << RunningRole);
                break;
            }
        }

        // Next, invalidate the running state of the old game (if it exists)
        if (oldGameId != 0) {
            for (int i = 0; i < m_VisibleApps.count(); i++) {
                if (m_VisibleApps[i].id == oldGameId) {
                    emit dataChanged(createIndex(i, 0),
                                     createIndex(i, 0),
                                     QVector<int>() << RunningRole);
                    break;
                }
            }
        }
    }
}

void AppModel::handleBoxArtLoaded(QSharedPointer<NvComputer> computer, NvApp app, QUrl /* image */)
{
    Q_ASSERT(computer == m_Computer);

    int index = -1;
    for (int i = 0; i < m_VisibleApps.count(); i++) {
        if (m_VisibleApps.at(i).id == app.id) {
            index = i;
            break;
        }
    }

    // Make sure we're not delivering a callback to an app that's already been removed
    if (index >= 0) {
        // Let our view know the box art data has changed for this app
        emit dataChanged(createIndex(index, 0),
                         createIndex(index, 0),
                         QVector<int>() << BoxArtRole);
    }
    else {
        qWarning() << "App not found for box art callback:" << app.name;
    }
}
