#pragma once
#include <QAbstractListModel>
#include <QHash>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QQmlEngine>
#include <QSet>
#include <QVariantMap>

#include <QNetworkReply>
#include <QJsonObject>

// Steam Workshop browsing for Wallpaper Engine (app 431960) through the Steam Web API.
// Needs the user's own Steam Web API key (see docs/STEAM_API_KEY.md).
class WorkshopQuery : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int sort READ sort WRITE setSort NOTIFY queryChanged)
    Q_PROPERTY(int days READ days WRITE setDays NOTIFY queryChanged)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY queryChanged)
    Q_PROPERTY(QStringList requiredTags READ requiredTags WRITE setRequiredTags NOTIFY queryChanged)
    Q_PROPERTY(QStringList excludedTags READ excludedTags WRITE setExcludedTags NOTIFY queryChanged)
    Q_PROPERTY(bool matchAllTags READ matchAllTags WRITE setMatchAllTags NOTIFY queryChanged)
    // Mural: leave out Windows-only application wallpapers and presets (settings for another
    // wallpaper, of which Mural plays only the preset's own picture or video)
    Q_PROPERTY(bool hideUnplayable READ hideUnplayable WRITE setHideUnplayable NOTIFY queryChanged)
    Q_PROPERTY(QString creatorSteamId READ creatorSteamId WRITE setCreatorSteamId NOTIFY queryChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(int total READ total NOTIFY countChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY countChanged)
    Q_PROPERTY(bool autoRefresh MEMBER m_autoRefresh NOTIFY queryChanged)

public:
    enum Sort { MostPopular = 0, MostSubscribed, TopRated, MostRecent, LastUpdated, MostViewedLoaded, Relevance };
    Q_ENUM(Sort)
    enum Roles {
        IdRole = Qt::UserRole + 1, TitleRole, PreviewRole, CreatorRole, CreatorNameRole, SubscriptionsRole,
        FavoritedRole, ViewsRole, VotesUpRole, VotesDownRole, ScoreRole, FileSizeRole, CreatedRole, UpdatedRole,
        TagsRole, TypeRole, RatingRole, ResolutionRole, DescriptionRole, InstalledRole, MatureRole,
    };

    explicit WorkshopQuery(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int sort() const { return m_sort; }
    void setSort(int s);
    int days() const { return m_days; }
    void setDays(int d);
    QString searchText() const { return m_search; }
    void setSearchText(const QString &s);
    QStringList requiredTags() const { return m_required; }
    void setRequiredTags(const QStringList &t);
    QStringList excludedTags() const { return m_excluded; }
    void setExcludedTags(const QStringList &t);
    bool matchAllTags() const { return m_matchAll; }
    void setMatchAllTags(bool m);
    bool hideUnplayable() const { return m_hideUnplayable; }
    void setHideUnplayable(bool h);
    QString creatorSteamId() const { return m_creator; }
    void setCreatorSteamId(const QString &s);
    bool loading() const { return m_reply != nullptr; }
    QString error() const { return m_error; }
    int total() const { return m_total; }
    bool hasMore() const;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void loadMore();
    Q_INVOKABLE QVariantMap get(int row) const;
    Q_INVOKABLE void refreshInstalled();

Q_SIGNALS:
    void queryChanged();
    void loadingChanged();
    void errorChanged();
    void countChanged();

private:
    void request(bool append);
    void onReply(QNetworkReply *reply, bool append);
    void fetchNames();
    void setError(const QString &e);
    void scheduleRefresh();

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_reply;
    QList<QVariantMap> m_items;
    QSet<QString> m_installed;
    int m_sort = MostPopular, m_days = 7, m_total = 0, m_page = 1;
    QString m_search, m_creator, m_cursor = QStringLiteral("*"), m_error;
    QStringList m_required, m_excluded;
    int m_lastRaw = 0; // items Steam returned for the last page (before Mural's filters)
    bool m_matchAll = true, m_autoRefresh = true, m_refreshQueued = false, m_hideUnplayable = true;
};

// One-off Workshop lookups (full details for one item) and helpers for the UI.
class WorkshopApi : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    explicit WorkshopApi(QObject *parent = nullptr);
    Q_INVOKABLE void fetchDetails(const QString &id);
    Q_INVOKABLE QVariantList tagCategories() const;
    Q_INVOKABLE QString bbcodeToHtml(const QString &bbcode) const;
    Q_INVOKABLE QString formatBytes(double bytes) const;
    Q_INVOKABLE QString formatCount(double n) const;
    Q_INVOKABLE void openInSteam(const QString &id) const;
    Q_INVOKABLE void openInBrowser(const QString &id) const;
    Q_INVOKABLE void openSteamApiKeyPage() const;
    // Mural: whether the Steam client runs (it does the downloading), and starting it quietly
    Q_INVOKABLE bool steamRunning() const;
    Q_INVOKABLE bool startSteam() const;
    Q_INVOKABLE bool isInstalled(const QString &id) const;
    Q_INVOKABLE QString installedPath(const QString &id) const;

    static QVariantMap parseItem(const QJsonObject &o);
    static QHash<QString, QString> &nameCache();

Q_SIGNALS:
    void detailsReady(const QString &id, const QVariantMap &details);
    void detailsFailed(const QString &id, const QString &error);

private:
    QNetworkAccessManager m_nam;
};
