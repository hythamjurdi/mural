#pragma once
#include <QSize>
#include "projectinfo.h"

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QQmlEngine>
#include <QSet>
#include <QTimer>

// Every wallpaper installed locally (Steam workshop subscriptions, Wallpaper Engine's own
// projects, extra folders and imported media), with search / filter / sort.
class Library : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY filterChanged)
    Q_PROPERTY(QStringList typeFilter READ typeFilter WRITE setTypeFilter NOTIFY filterChanged)
    Q_PROPERTY(QStringList ratingFilter READ ratingFilter WRITE setRatingFilter NOTIFY filterChanged)
    Q_PROPERTY(QStringList tagFilter READ tagFilter WRITE setTagFilter NOTIFY filterChanged)
    Q_PROPERTY(bool favoritesOnly READ favoritesOnly WRITE setFavoritesOnly NOTIFY filterChanged)
    Q_PROPERTY(bool hideUnsupported READ hideUnsupported WRITE setHideUnsupported NOTIFY filterChanged)
    // Mural: hide Wallpaper Engine's own example wallpapers; hide ones smaller than a size
    Q_PROPERTY(bool hideBuiltIn READ hideBuiltIn WRITE setHideBuiltIn NOTIFY filterChanged)
    Q_PROPERTY(QSize minResolution READ minResolution WRITE setMinResolution NOTIFY filterChanged)
    Q_PROPERTY(int builtInCount READ builtInCount NOTIFY countChanged)
    Q_PROPERTY(int sortMode READ sortMode WRITE setSortMode NOTIFY filterChanged)
    // When set, the filters are remembered under this name (~/.config/mural/filters.conf)
    Q_PROPERTY(QString persistKey READ persistKey WRITE setPersistKey NOTIFY persistKeyChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(QStringList allTags READ allTags NOTIFY countChanged)
    Q_PROPERTY(QStringList roots READ roots NOTIFY countChanged)
    Q_PROPERTY(int unusableCount READ unusableCount NOTIFY countChanged)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        PathRole,
        TitleRole,
        TypeRole,
        PreviewRole,
        TagsRole,
        RatingRole,
        FavoriteRole,
        BrokenRole,
        SupportedRole,
        AddedRole,
        WorkshopIdRole,
        ResolutionRole,
    };
    Q_ENUM(Roles)
    enum SortMode { SortTitle = 0, SortNewest, SortOldest, SortType };
    Q_ENUM(SortMode)

    explicit Library(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString searchText() const { return m_search; }
    void setSearchText(const QString &s);
    QStringList typeFilter() const { return m_types; }
    void setTypeFilter(const QStringList &t);
    QStringList ratingFilter() const { return m_ratings; }
    void setRatingFilter(const QStringList &r);
    QStringList tagFilter() const { return m_tags; }
    void setTagFilter(const QStringList &t);
    bool favoritesOnly() const { return m_favoritesOnly; }
    void setFavoritesOnly(bool f);
    bool hideUnsupported() const { return m_hideUnsupported; }
    void setHideUnsupported(bool h);
    bool hideBuiltIn() const { return m_hideBuiltIn; }
    void setHideBuiltIn(bool h);
    QSize minResolution() const { return m_minRes; }
    void setMinResolution(const QSize &s);
    int builtInCount() const;
    int sortMode() const { return m_sort; }
    void setSortMode(int m);
    QString persistKey() const { return m_persistKey; }
    void setPersistKey(const QString &k);
    bool loading() const { return m_loading; }
    int totalCount() const { return m_all.size(); }
    QStringList allTags() const;
    QStringList roots() const { return m_roots; }
    int unusableCount() const;
    Q_INVOKABLE bool isUsable(const QString &path) const;

    Q_INVOKABLE void rescan();
    Q_INVOKABLE QVariantMap get(int row) const;
    Q_INVOKABLE int indexOfPath(const QString &path) const;
    Q_INVOKABLE bool hasId(const QString &id) const;
    Q_INVOKABLE QString pathForId(const QString &id) const;
    Q_INVOKABLE QString randomPath(const QString &exclude = QString()) const;
    Q_INVOKABLE QString neighbourPath(const QString &current, int step) const;
    Q_INVOKABLE QString importFile(const QString &fileOrUrl);

Q_SIGNALS:
    void persistKeyChanged();
    void filterChanged();
    void loadingChanged();
    void countChanged();
    void itemAdded(const QString &id, const QString &title, const QString &path);

private:
    void applyFilter();
    void onScanned();
    bool accepts(const ProjectInfo &p) const;
    bool usable(const ProjectInfo &p) const;

    QList<ProjectInfo> m_all;
    QList<int> m_visible;
    QSet<QString> m_knownIds;
    QStringList m_roots;
    QString m_search;
    QStringList m_types, m_ratings, m_tags;
    bool m_favoritesOnly = false;
    bool m_hideUnsupported = false;
    bool m_hideBuiltIn = false;
    QSize m_minRes;
    int m_sort = SortTitle;
    QString m_persistKey;
    bool m_restoring = false;
    void saveFilters();
    bool m_loading = false;
    bool m_initialScanDone = false;
    bool m_rescanQueued = false;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QFutureWatcher<QList<ProjectInfo>> m_future;
};
