#include "boxartmanager.h"
#include "../path.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QReadWriteLock>
#include <QRunnable>
#include <QSaveFile>

static QReadWriteLock s_CacheLock;

QSet<QString> BoxArtManager::s_Checked;
QMutex BoxArtManager::s_CheckLock;

BoxArtManager::BoxArtManager(QObject *parent) :
    QObject(parent),
    m_BoxArtDir(Path::getBoxArtCacheDir()),
    m_ThreadPool(this)
{
    // 4 is a good balance between fast loading for large
    // app grids and not crushing GFE with tons of requests
    // and causing UI jank from constantly stalling to decode
    // new images.
    m_ThreadPool.setMaxThreadCount(4);
    QDir boxArtDir(m_BoxArtDir);
    if (!boxArtDir.exists()) {
        boxArtDir.mkpath(".");
    }
}

namespace {

// Where a cover lives, and the only place that answers it. Composition only: it creates
// nothing, so a caller that is merely asking whether we already have one does not leave a
// trail of empty directories behind.
QString boxArtFilePath(NvComputer* computer, int appId)
{
    return QDir(Path::getBoxArtCacheDir())
            .filePath(computer->uuid + QLatin1Char('/') + QString::number(appId) + ".png");
}

} // namespace

QString
BoxArtManager::getFilePathForBoxArt(QSharedPointer<NvComputer> computer, int appId)
{
    QDir dir(Path::getBoxArtCacheDir());

    // Create the cache directory if it did not already exist
    if (!dir.exists(computer->uuid)) {
        dir.mkpath(computer->uuid);
    }

    return boxArtFilePath(computer.data(), appId);
}

QUrl
BoxArtManager::cachedBoxArt(NvComputer* computer, int appId)
{
    QFile file(boxArtFilePath(computer, appId));
    if (!file.exists() || file.size() == 0) {
        return QUrl();
    }

    return QUrl::fromLocalFile(file.fileName());
}

class NetworkBoxArtLoadTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    NetworkBoxArtLoadTask(BoxArtManager* boxArtManager, QSharedPointer<NvComputer> computer, NvApp& app)
        : m_Bam(boxArtManager),
          m_Computer(computer),
          m_App(app)
    {
        connect(this, &NetworkBoxArtLoadTask::boxArtFetchCompleted,
                boxArtManager, &BoxArtManager::handleBoxArtLoadComplete);
    }

signals:
    void boxArtFetchCompleted(QSharedPointer<NvComputer> computer, NvApp app, QUrl image);

private:
    void run()
    {
        QUrl image = m_Bam->loadBoxArtFromNetwork(m_Computer, m_App.id);
        if (image.isEmpty() && !m_Computer->isDeleted()) {
            // Give it another shot if it fails once
            image = m_Bam->loadBoxArtFromNetwork(m_Computer, m_App.id);
        }
        emit boxArtFetchCompleted(m_Computer, m_App, image);
    }

    BoxArtManager* m_Bam;
    QSharedPointer<NvComputer> m_Computer;
    NvApp m_App;
};

/*
 * Whether the cover already on disk should be fetched again.
 *
 * Nothing in this cache ever expired: loadBoxArt() returned the file if it existed, so a
 * cover corrected on the host never reached a client that had already stored the old one —
 * the only thing that ever cleared it was deleting the host. That left covers from before
 * the host learned to look for portrait artwork on display indefinitely.
 *
 * The size is read from the image header, not by decoding it, and the answer is remembered
 * for the rest of the run either way, so this costs one small read per game per launch and
 * nothing afterwards.
 */
void BoxArtManager::forgetCheckedCovers()
{
    QMutexLocker lock(&s_CheckLock);
    s_Checked.clear();
}

bool BoxArtManager::needsRefresh(const QString& path)
{
    QMutexLocker lock(&s_CheckLock);

    if (s_Checked.contains(path)) {
        return false;
    }
    s_Checked.insert(path);

    QImageReader reader(path);
    QSize size = reader.size();

    // An unreadable header is not something a re-fetch is likely to fix, and re-fetching on
    // it would turn a corrupt file into a download on every launch.
    return size.isValid() && size.height() < MinCoverHeight;
}

QUrl BoxArtManager::loadBoxArt(QSharedPointer<NvComputer> computer, NvApp& app)
{
    {
        QReadLocker lock(&s_CacheLock);
        if (computer->isDeleted()) {
            return QUrl("qrc:/res/no_app_image.png");
        }

        // Try to open the cached file if it exists and contains data
        QFile cacheFile(getFilePathForBoxArt(computer, app.id));
        if (cacheFile.exists() && cacheFile.size() > 0) {
            if (needsRefresh(cacheFile.fileName())) {
                startFetch(computer, app);

                // Keep showing what we have while the better one downloads — a small cover
                // beats the placeholder — but hand back a URL that differs from the one the
                // next call will produce.
                //
                // ⚠️ That difference is the whole mechanism. QML caches a pixmap against its
                // full URL, so a file replaced under the same name is never re-read and the
                // refreshed cover would only appear on the next launch. When the download
                // lands, boxArtLoadComplete makes the view ask again; needsRefresh() has
                // already recorded this path, so that call returns the bare file URL — a
                // different URL, hence a reload. The query itself is dropped when the URL is
                // turned back into a path, so the same file is opened either way.
                //
                // Deliberately confined to this branch: a cover that does not need refreshing
                // is served exactly as before, so if this ever stops working it can only
                // affect covers that were already wrong.
                QUrl url = QUrl::fromLocalFile(cacheFile.fileName());
                url.setQuery(QStringLiteral("refresh=1"));
                return url;
            }
            return QUrl::fromLocalFile(cacheFile.fileName());
        }
    }

    // If we get here, we need to fetch asynchronously.
    // Kick off a worker on our thread pool to do just that.
    startFetch(computer, app);

    // Return the placeholder then we can notify the caller
    // later when the real image is ready.
    return QUrl("qrc:/res/no_app_image.png");
}

void BoxArtManager::deleteBoxArt(QSharedPointer<NvComputer> computer)
{
    QWriteLocker lock(&s_CacheLock);
    QDir dir(Path::getBoxArtCacheDir());

    // Delete everything in this computer's box art directory
    if (dir.cd(computer->uuid)) {
        dir.removeRecursively();
    }
}

void BoxArtManager::startFetch(QSharedPointer<NvComputer> computer, NvApp& app)
{
    // One download per cover at a time: a second request while the first is running is
    // answered by the first one's boxArtLoadComplete, which refreshes every view of it.
    QPair<QString, int> fetchKey(computer->uuid, app.id);
    if (m_PendingFetches.contains(fetchKey)) {
        return;
    }
    m_PendingFetches.insert(fetchKey);
    m_ThreadPool.start(new NetworkBoxArtLoadTask(this, computer, app));
}

void BoxArtManager::handleBoxArtLoadComplete(QSharedPointer<NvComputer> computer, NvApp app, QUrl image)
{
    m_PendingFetches.remove(qMakePair(computer->uuid, app.id));

    if (!image.isEmpty() && !computer->isDeleted()) {
        emit boxArtLoadComplete(computer, app, image);
    }
}

QUrl BoxArtManager::loadBoxArtFromNetwork(QSharedPointer<NvComputer> computer, int appId)
{
    if (computer->isDeleted()) {
        return QUrl();
    }

    NvHTTP http(computer.data());

    QImage image;
    try {
        image = http.getBoxArt(appId);
    } catch (...) {}

    // Cache the box art on disk atomically if it loaded
    if (!image.isNull()) {
        QReadLocker lock(&s_CacheLock);
        if (computer->isDeleted()) {
            return QUrl();
        }

        QDir boxArtDir(m_BoxArtDir);
        if (!boxArtDir.mkpath(computer->uuid) && !QDir(boxArtDir.filePath(computer->uuid)).exists()) {
            return QUrl();
        }

        QString cachePath = getFilePathForBoxArt(computer, appId);
        QSaveFile saveFile(cachePath);
        if (saveFile.open(QIODevice::WriteOnly) && image.save(&saveFile, "PNG") && saveFile.commit()) {
            return QUrl::fromLocalFile(cachePath);
        }
    }

    return QUrl();
}

#include "boxartmanager.moc"
