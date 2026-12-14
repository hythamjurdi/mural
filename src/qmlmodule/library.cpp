#include "library.h"
#include "muralconfig.h"
#include "renderer.h"
#include "steampaths.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QRandomGenerator>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QtConcurrent>
#include <QMap>
#include <QSet>

static QList<ProjectInfo> scanRoots(const QStringList &roots)
{
    QList<ProjectInfo> out;
    QSet<QString> seen;
    for (const QString &root : roots) {
        QDir dir(root);
        const auto entries = dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::Readable);
        for (const QFileInfo &fi : entries) {
            if (fi.isDir() && !QFile::exists(fi.absoluteFilePath() + "/project.json"))
                continue;
            if (fi.isFile() && !Projects::isMediaFile(fi.absoluteFilePath()))
                continue;
            ProjectInfo p = Projects::read(fi.absoluteFilePath());
            if (!p.valid || seen.contains(p.path))
                continue;
            p.properties.clear(); // keep the model light: properties are read on demand
            p.builtIn = p.path.contains(QLatin1String("/wallpaper_engine/projects/defaultprojects/"), Qt::CaseInsensitive);
            Projects::readResolution(p);
            seen.insert(p.path);
            out << p;
        }
    }
    return out;
}

Library::Library(QObject *parent)
    : QAbstractListModel(parent)
{
    connect(this, &Library::filterChanged, this, &Library::saveFilters);
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(2500);
    connect(&m_debounce, &QTimer::timeout, this, &Library::rescan);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_future, &QFutureWatcher<QList<ProjectInfo>>::finished, this, &Library::onScanned);
    connect(MuralConfig::instance(), &MuralConfig::changed, this, [this] {
        // favourites / broken flags changed: refresh roles cheaply
        if (!m_visible.isEmpty())
            Q_EMIT dataChanged(index(0), index(m_visible.size() - 1), {FavoriteRole, BrokenRole});
        if (m_favoritesOnly || m_hideUnsupported)
            applyFilter();
        else
            Q_EMIT countChanged();
    });
    QTimer::singleShot(0, this, &Library::rescan);
}

void Library::rescan()
{
    if (m_future.isRunning()) {
        m_rescanQueued = true;
        return;
    }
    m_roots = SteamPaths::projectRoots();
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    for (const QString &r : std::as_const(m_roots))
        m_watcher.addPath(r);
    m_loading = true;
    Q_EMIT loadingChanged();
    m_future.setFuture(QtConcurrent::run(scanRoots, m_roots));
}

void Library::onScanned()
{
    const QList<ProjectInfo> result = m_future.result();
    if (m_initialScanDone) {
        for (const ProjectInfo &p : result)
            if (!m_knownIds.contains(p.path))
                Q_EMIT itemAdded(p.id, p.title, p.path);
    }
    m_all = result;
    m_knownIds.clear();
    for (const ProjectInfo &p : std::as_const(m_all))
        m_knownIds.insert(p.path);
    m_initialScanDone = true;
    m_loading = false;
    applyFilter();            // model is ready before anyone hears "loading finished"
    Q_EMIT loadingChanged();
    if (m_rescanQueued) {
        m_rescanQueued = false;
        rescan();
    }
}

// Can this wallpaper actually play here? (not a Windows-only type, files present, not disabled
// after crashing, and a renderer for its type is installed)
bool Library::usable(const ProjectInfo &p) const
{
    if (!p.supported || MuralConfig::instance()->isBroken(p.id))
        return false;
    if (p.type == QLatin1String("scene")) {
        static const bool lwe = !QStandardPaths::findExecutable(MuralConfig::instance()->sceneRendererBinary()).isEmpty();
        return lwe || Renderer::kdeSceneRendererAvailable();
    }
    if (p.type == QLatin1String("video")) {
        static const bool mpv = !QStandardPaths::findExecutable(QStringLiteral("mpv")).isEmpty();
        return mpv;
    }
    return true;
}

int Library::unusableCount() const
{
    int n = 0;
    for (const ProjectInfo &p : m_all)
        if (!usable(p))
            ++n;
    return n;
}

bool Library::isUsable(const QString &path) const
{
    for (const ProjectInfo &p : m_all)
        if (p.path == path)
            return usable(p);
    return false;
}

bool Library::accepts(const ProjectInfo &p) const
{
    if (m_hideUnsupported && !usable(p))
        return false;
    if (m_hideBuiltIn && p.builtIn)
        return false;
    // wallpapers that fit any screen (web, 3D, auto-sized scenes) or whose size is unknown stay
    if (m_minRes.isValid() && p.width > 0 && p.height > 0
        && (p.width < m_minRes.width() || p.height < m_minRes.height()))
        return false;
    if (!m_types.isEmpty() && !m_types.contains(p.type, Qt::CaseInsensitive))
        return false;
    if (!m_ratings.isEmpty() && !m_ratings.contains(p.contentRating, Qt::CaseInsensitive))
        return false;
    for (const QString &t : m_tags)
        if (!p.tags.contains(t, Qt::CaseInsensitive))
            return false;
    if (m_favoritesOnly && !MuralConfig::instance()->isFavorite(p.id))
        return false;
    if (!m_search.isEmpty()) {
        if (!p.title.contains(m_search, Qt::CaseInsensitive) && !p.id.contains(m_search, Qt::CaseInsensitive)
            && !p.tags.join(' ').contains(m_search, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

void Library::applyFilter()
{
    beginResetModel();
    m_visible.clear();
    for (int i = 0; i < m_all.size(); ++i)
        if (accepts(m_all[i]))
            m_visible << i;
    std::sort(m_visible.begin(), m_visible.end(), [this](int a, int b) {
        const ProjectInfo &pa = m_all[a], &pb = m_all[b];
        switch (m_sort) {
        case SortNewest: return pa.added > pb.added;
        case SortOldest: return pa.added < pb.added;
        case SortType:
            if (pa.type != pb.type)
                return pa.type < pb.type;
            [[fallthrough]];
        default: return QString::localeAwareCompare(pa.title, pb.title) < 0;
        }
    });
    endResetModel();
    Q_EMIT countChanged();
}

int Library::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_visible.size();
}

QVariant Library::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_visible.size())
        return {};
    const ProjectInfo &p = m_all[m_visible[index.row()]];
    switch (role) {
    case Qt::DisplayRole:
    case TitleRole: return p.title;
    case IdRole: return p.id;
    case PathRole: return p.path;
    case TypeRole: return p.type;
    case PreviewRole: return p.preview.isEmpty() ? QString() : QUrl::fromLocalFile(p.preview).toString();
    case TagsRole: return p.tags;
    case RatingRole: return p.contentRating;
    case FavoriteRole: return MuralConfig::instance()->isFavorite(p.id);
    case BrokenRole: return MuralConfig::instance()->isBroken(p.id);
    case SupportedRole: return p.supported;
    case AddedRole: return p.added;
    case WorkshopIdRole: return QString::number(p.workshopId);
    case ResolutionRole: return p.width > 0 ? QStringLiteral("%1×%2").arg(p.width).arg(p.height) : QString();
    }
    return {};
}

QHash<int, QByteArray> Library::roleNames() const
{
    return {
        {IdRole, "wallpaperId"}, {PathRole, "path"}, {TitleRole, "title"}, {TypeRole, "type"},
        {PreviewRole, "preview"}, {TagsRole, "tags"}, {RatingRole, "contentRating"},
        {FavoriteRole, "favorite"}, {BrokenRole, "broken"}, {SupportedRole, "supported"},
        {AddedRole, "added"}, {WorkshopIdRole, "workshopId"}, {ResolutionRole, "resolution"},
    };
}

#define SETTER(fn, member, type)          \
    void Library::fn(const type &v)       \
    {                                     \
        if (member == v)                  \
            return;                       \
        member = v;                       \
        Q_EMIT filterChanged();           \
        applyFilter();                    \
    }
SETTER(setSearchText, m_search, QString)
SETTER(setTypeFilter, m_types, QStringList)
SETTER(setRatingFilter, m_ratings, QStringList)
SETTER(setTagFilter, m_tags, QStringList)
#undef SETTER

void Library::setFavoritesOnly(bool f)
{
    if (m_favoritesOnly == f) return;
    m_favoritesOnly = f;
    Q_EMIT filterChanged();
    applyFilter();
}

void Library::setHideUnsupported(bool h)
{
    if (m_hideUnsupported == h) return;
    m_hideUnsupported = h;
    Q_EMIT filterChanged();
    applyFilter();
}

void Library::setHideBuiltIn(bool h)
{
    if (m_hideBuiltIn == h) return;
    m_hideBuiltIn = h;
    Q_EMIT filterChanged();
    applyFilter();
}

void Library::setMinResolution(const QSize &s)
{
    const QSize v = (s.width() > 0 && s.height() > 0) ? s : QSize();
    if (m_minRes == v) return;
    m_minRes = v;
    Q_EMIT filterChanged();
    applyFilter();
}

int Library::builtInCount() const
{
    int n = 0;
    for (const ProjectInfo &p : m_all)
        n += p.builtIn ? 1 : 0;
    return n;
}

void Library::setSortMode(int m)
{
    if (m_sort == m) return;
    m_sort = m;
    Q_EMIT filterChanged();
    applyFilter();
}

QStringList Library::allTags() const
{
    QMap<QString, int> counts;
    for (const ProjectInfo &p : m_all)
        for (const QString &t : p.tags)
            counts[t]++;
    return counts.keys();
}

QVariantMap Library::get(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return {};
    return m_all[m_visible[row]].toMap();
}

int Library::indexOfPath(const QString &path) const
{
    for (int i = 0; i < m_visible.size(); ++i)
        if (m_all[m_visible[i]].path == path)
            return i;
    return -1;
}

bool Library::hasId(const QString &id) const
{
    for (const ProjectInfo &p : m_all)
        if (p.id == id || QString::number(p.workshopId) == id)
            return true;
    return false;
}

QString Library::pathForId(const QString &id) const
{
    for (const ProjectInfo &p : m_all)
        if (p.id == id || QString::number(p.workshopId) == id)
            return p.path;
    return {};
}

QString Library::randomPath(const QString &exclude) const
{
    QList<int> pool;
    for (int i : m_visible)
        if (m_all[i].supported && m_all[i].path != exclude && !MuralConfig::instance()->isBroken(m_all[i].id))
            pool << i;
    if (pool.isEmpty())
        return exclude;
    return m_all[pool[QRandomGenerator::global()->bounded(int(pool.size()))]].path;
}

QString Library::neighbourPath(const QString &current, int step) const
{
    if (m_visible.isEmpty())
        return current;
    int idx = indexOfPath(current);
    for (int tries = 0; tries < m_visible.size(); ++tries) {
        idx = (idx + step + m_visible.size()) % m_visible.size();
        const ProjectInfo &p = m_all[m_visible[idx]];
        if (p.supported && !MuralConfig::instance()->isBroken(p.id))
            return p.path;
    }
    return current;
}

QString Library::importFile(const QString &fileOrUrl)
{
    const QString src = fileOrUrl.startsWith(QLatin1String("file:")) ? QUrl(fileOrUrl).toLocalFile() : fileOrUrl;
    QFileInfo fi(src);
    if (!fi.exists())
        return {};
    const QString dest = SteamPaths::importedDir() + "/" + fi.fileName();
    if (!QFile::exists(dest)) {
        // A symlink keeps disk usage at zero; fall back to a copy if linking fails.
        if (!QFile::link(fi.absoluteFilePath(), dest))
            QFile::copy(fi.absoluteFilePath(), dest);
    }
    m_debounce.start(100);
    return dest;
}

static QSettings filterSettings()
{
    return QSettings(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/mural/filters.conf"),
                     QSettings::IniFormat);
}

void Library::setPersistKey(const QString &k)
{
    if (k == m_persistKey)
        return;
    m_persistKey = k;
    Q_EMIT persistKeyChanged();
    if (k.isEmpty())
        return;
    auto s = filterSettings();
    s.beginGroup(QStringLiteral("library-") + k);
    if (!s.contains(QStringLiteral("sort")))
        return;
    m_restoring = true;
    setSearchText(s.value(QStringLiteral("search")).toString());
    setTypeFilter(s.value(QStringLiteral("types")).toStringList());
    setRatingFilter(s.value(QStringLiteral("ratings")).toStringList());
    setTagFilter(s.value(QStringLiteral("tags")).toStringList());
    setFavoritesOnly(s.value(QStringLiteral("favorites")).toBool());
    setHideUnsupported(s.value(QStringLiteral("hideUnsupported"), m_hideUnsupported).toBool());
    setHideBuiltIn(s.value(QStringLiteral("hideBuiltIn"), m_hideBuiltIn).toBool());
    setMinResolution(s.value(QStringLiteral("minResolution"), m_minRes).toSize());
    setSortMode(s.value(QStringLiteral("sort")).toInt());
    m_restoring = false;
}

void Library::saveFilters()
{
    if (m_persistKey.isEmpty() || m_restoring)
        return;
    auto s = filterSettings();
    s.beginGroup(QStringLiteral("library-") + m_persistKey);
    s.setValue(QStringLiteral("search"), m_search);
    s.setValue(QStringLiteral("types"), m_types);
    s.setValue(QStringLiteral("ratings"), m_ratings);
    s.setValue(QStringLiteral("tags"), m_tags);
    s.setValue(QStringLiteral("favorites"), m_favoritesOnly);
    s.setValue(QStringLiteral("hideUnsupported"), m_hideUnsupported);
    s.setValue(QStringLiteral("hideBuiltIn"), m_hideBuiltIn);
    s.setValue(QStringLiteral("minResolution"), m_minRes);
    s.setValue(QStringLiteral("sort"), m_sort);
}
