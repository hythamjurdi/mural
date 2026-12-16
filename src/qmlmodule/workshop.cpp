#include "workshop.h"
#include "muralconfig.h"
#include "steampaths.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <QDateTime>
#include <QUrl>
#include <unistd.h>
#include <QFileInfo>
#include <QStandardPaths>
#include <QProcess>

// MURAL_STEAM_API_BASE lets tests point at a mock server.
static const QString kApi = qEnvironmentVariableIsSet("MURAL_STEAM_API_BASE") ? qEnvironmentVariable("MURAL_STEAM_API_BASE")
                                                                             : QStringLiteral("https://api.steampowered.com");

// Mural: QUrlQuery leaves '+' and '/' as they are, and Steam reads a '+' as a space: the
// paging cursors (base64, full of '+' and '/') then break and the next page comes back empty.
// Every value is percent-encoded here instead.
static void setEncodedQuery(QUrl &url, const QUrlQuery &q)
{
    QStringList parts;
    for (const auto &kv : q.queryItems(QUrl::FullyDecoded))
        parts << QString::fromLatin1(QUrl::toPercentEncoding(kv.first, "[]") + '=' + QUrl::toPercentEncoding(kv.second));
    url.setQuery(parts.join(QLatin1Char('&')), QUrl::StrictMode);
}

// Mural: Qt's error text for a failed request quotes the whole URL, API key included; this one doesn't.
static QString SafeError(QNetworkReply *reply, int http)
{
    if (http > 0)
        return QObject::tr("HTTP %1 %2").arg(http).arg(reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString()).trimmed();
    QString e = reply->errorString();
    const QString key = MuralConfig::instance()->steamApiKey().trimmed();
    if (!key.isEmpty())
        e.replace(key, QStringLiteral("…"));
    e.remove(QRegularExpression(QStringLiteral("\\?[^ ]*key=[^ &]*")));
    return e;
}

static const QStringList kTypes = {"Scene", "Video", "Web", "Application"};
static const QStringList kRatings = {"Everyone", "Questionable", "Mature"};
// Steam's exact tag strings (ultrawide / multi-monitor tags carry a prefix)
static const QStringList kResolutions = {"Ultrawide 3440 x 1440", "Ultrawide 2560 x 1080", "Ultrawide Standard Definition",
                                         "3840 x 2160", "2560 x 1440", "1920 x 1080", "1366 x 768", "1280 x 720", "Standard Definition",
                                         "Dual 3840 x 1080", "Dual 5120 x 1440", "Dual 7680 x 2160", "Dual Standard Definition",
                                         "Triple 5760 x 1080", "Triple 7680 x 1440", "Triple 11520 x 2160", "Triple Standard Definition",
                                         "Portrait 1080 x 1920", "Portrait 1440 x 2560", "Portrait 2160 x 3840", "Portrait Standard Definition",
                                         "Other resolution", "Dynamic resolution"};

QHash<QString, QString> &WorkshopApi::nameCache()
{
    static QHash<QString, QString> cache;
    return cache;
}

QVariantMap WorkshopApi::parseItem(const QJsonObject &o)
{
    QVariantMap m;
    m["id"] = o.value("publishedfileid").toString();
    m["title"] = o.value("title").toString();
    m["preview"] = o.value("preview_url").toString();
    m["creator"] = o.value("creator").toString();
    m["subscriptions"] = o.value("subscriptions").toVariant().toDouble();
    m["lifetimeSubscriptions"] = o.value("lifetime_subscriptions").toVariant().toDouble();
    m["favorited"] = o.value("favorited").toVariant().toDouble();
    m["views"] = o.value("views").toVariant().toDouble();
    m["fileSize"] = o.value("file_size").toVariant().toDouble();
    m["created"] = QDateTime::fromSecsSinceEpoch(o.value("time_created").toVariant().toLongLong());
    m["updated"] = QDateTime::fromSecsSinceEpoch(o.value("time_updated").toVariant().toLongLong());
    m["description"] = o.contains("file_description") ? o.value("file_description").toString() : o.value("short_description").toString();
    const QJsonObject votes = o.value("vote_data").toObject();
    m["votesUp"] = votes.value("votes_up").toVariant().toDouble();
    m["votesDown"] = votes.value("votes_down").toVariant().toDouble();
    m["score"] = votes.value("score").toDouble();
    m["comments"] = o.value("num_comments_public").toVariant().toDouble();
    QStringList tags;
    QString type, rating = QStringLiteral("Everyone"), resolution;
    for (const auto &t : o.value("tags").toArray()) {
        const QString tag = t.toObject().value("tag").toString();
        tags << tag;
        if (kTypes.contains(tag, Qt::CaseInsensitive))
            type = tag;
        else if (kRatings.contains(tag, Qt::CaseInsensitive))
            rating = tag;
        else if (tag.contains(QLatin1String(" x ")) || tag.contains(QLatin1String("Definition")) || tag.contains(QLatin1String("resolution"), Qt::CaseInsensitive))
            resolution = tag;
    }
    // Mural: a preset (settings, maybe a picture or video, for another wallpaper) carries no
    // wallpaper type of its own, or a "Preset" tag, and lists that wallpaper as a required item
    const bool presetTag = tags.contains(QStringLiteral("Preset"), Qt::CaseInsensitive);
    const bool needsOther = o.value("num_children").toInt() > 0 || !o.value("children").toArray().isEmpty();
    const bool preset = presetTag || (needsOther && type.isEmpty());
    if (preset)
        type = QStringLiteral("Preset");
    m["preset"] = preset;
    m["tags"] = tags;
    m["type"] = type;
    m["contentRating"] = rating;
    m["resolution"] = resolution;
    m["mature"] = rating == QLatin1String("Mature") || o.value("maybe_inappropriate_sex").toBool();
    return m;
}

// ======================================================================================

WorkshopQuery::WorkshopQuery(QObject *parent)
    : QAbstractListModel(parent)
{
    connect(MuralConfig::instance(), &MuralConfig::changed, this, [this] {
        // API key or content filter changed
        if (m_autoRefresh && (m_items.isEmpty() || !m_error.isEmpty()))
            scheduleRefresh();
    });
}

void WorkshopQuery::scheduleRefresh()
{
    if (m_refreshQueued)
        return;
    m_refreshQueued = true;
    QTimer::singleShot(350, this, [this] {
        m_refreshQueued = false;
        refresh();
    });
}

#define QSETTER(fn, member, type)                \
    void WorkshopQuery::fn(const type &v)        \
    {                                            \
        if (member == v)                         \
            return;                              \
        member = v;                              \
        Q_EMIT queryChanged();                   \
        if (m_autoRefresh)                       \
            scheduleRefresh();                   \
    }
QSETTER(setSearchText, m_search, QString)
QSETTER(setRequiredTags, m_required, QStringList)
QSETTER(setExcludedTags, m_excluded, QStringList)
QSETTER(setCreatorSteamId, m_creator, QString)
#undef QSETTER

void WorkshopQuery::setSort(int s)
{
    if (m_sort == s)
        return;
    const bool onlyResort = s == MostViewedLoaded && !m_items.isEmpty();
    m_sort = s;
    Q_EMIT queryChanged();
    if (onlyResort) {
        beginResetModel();
        std::stable_sort(m_items.begin(), m_items.end(),
                         [](const QVariantMap &a, const QVariantMap &b) { return a["views"].toDouble() > b["views"].toDouble(); });
        endResetModel();
        return;
    }
    if (m_autoRefresh)
        scheduleRefresh();
}

void WorkshopQuery::setDays(int d)
{
    if (m_days == d)
        return;
    m_days = d;
    Q_EMIT queryChanged();
    if (m_autoRefresh)
        scheduleRefresh();
}

void WorkshopQuery::setMatchAllTags(bool m)
{
    if (m_matchAll == m)
        return;
    m_matchAll = m;
    Q_EMIT queryChanged();
    if (m_autoRefresh)
        scheduleRefresh();
}

void WorkshopQuery::setHideUnplayable(bool h)
{
    if (m_hideUnplayable == h)
        return;
    m_hideUnplayable = h;
    Q_EMIT queryChanged();
    if (m_autoRefresh)
        scheduleRefresh();
}

bool WorkshopQuery::hasMore() const
{
    if (m_cursor.isEmpty())
        return false;
    // Steam sometimes reports a total of 0 for queries that do have results (seen with
    // excluded tags): then keep paging while pages come back with items
    if (m_total <= 0)
        return m_lastRaw > 0;
    return m_items.size() < m_total;
}

void WorkshopQuery::setError(const QString &e)
{
    if (m_error == e)
        return;
    m_error = e;
    Q_EMIT errorChanged();
}

void WorkshopQuery::refresh()
{
    refreshInstalled();
    m_cursor = QStringLiteral("*");
    m_page = 1;
    request(false);
}

void WorkshopQuery::loadMore()
{
    if (!loading() && hasMore())
        request(true);
}

void WorkshopQuery::request(bool append)
{
    const QString key = MuralConfig::instance()->steamApiKey().trimmed();
    if (key.isEmpty()) {
        setError(tr("Add your Steam Web API key in Settings to browse the Workshop."));
        if (!append) {
            beginResetModel();
            m_items.clear();
            m_total = 0;
            endResetModel();
            Q_EMIT countChanged();
        }
        return;
    }
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
    }

    QUrlQuery q;
    q.addQueryItem("key", key);
    q.addQueryItem("appid", SteamPaths::WallpaperEngineAppId);
    q.addQueryItem("numperpage", QString::number(MuralConfig::instance()->workshopPageSize()));
    q.addQueryItem("return_tags", "true");
    q.addQueryItem("return_vote_data", "true");
    q.addQueryItem("return_short_description", "true");
    q.addQueryItem("return_children", "true"); // presets list the wallpaper they are for

    QStringList excluded = m_excluded;
    if (!MuralConfig::instance()->showMature() && !m_required.contains("Mature"))
        excluded << "Mature";
    if (!MuralConfig::instance()->showQuestionable() && !m_required.contains("Questionable"))
        excluded << "Questionable";
    if (m_hideUnplayable) {
        for (const QString &t : {QStringLiteral("Application"), QStringLiteral("Preset")})
            if (!m_required.contains(t, Qt::CaseInsensitive))
                excluded << t;
    }
    // Mural: a wallpaper has one type, one age rating and (at most) one resolution, so several
    // picked in one of those means "any of them": asked as "none of the others" (Steam's
    // "match all" would otherwise want one wallpaper to carry all of them)
    QStringList required = m_required;
    for (const QStringList *group : {&kTypes, &kRatings, &kResolutions}) {
        QStringList picked;
        for (const QString &t : std::as_const(required))
            if (group->contains(t, Qt::CaseInsensitive))
                picked << t;
        if (picked.size() < 2)
            continue;
        for (const QString &t : std::as_const(picked))
            required.removeAll(t);
        for (const QString &t : *group)
            if (!picked.contains(t, Qt::CaseInsensitive) && !excluded.contains(t, Qt::CaseInsensitive))
                excluded << t;
    }
    for (int i = 0; i < required.size(); ++i)
        q.addQueryItem(QStringLiteral("requiredtags[%1]").arg(i), required[i]);
    for (int i = 0; i < excluded.size(); ++i)
        q.addQueryItem(QStringLiteral("excludedtags[%1]").arg(i), excluded[i]);

    QUrl url;
    if (!m_creator.isEmpty()) {
        // One author's wallpapers
        url = QUrl(kApi + "/IPublishedFileService/GetUserFiles/v1/");
        q.addQueryItem("steamid", m_creator);
        q.addQueryItem("page", QString::number(append ? m_page + 1 : 1));
        q.addQueryItem("return_previews", "false");
        q.addQueryItem("type", "0");
        q.addQueryItem("sortmethod", m_sort == MostRecent ? "creationorder" : m_sort == LastUpdated ? "lastupdated" : "subscriptions");
    } else {
        url = QUrl(kApi + "/IPublishedFileService/QueryFiles/v1/");
        q.addQueryItem("creator_appid", SteamPaths::WallpaperEngineAppId);
        q.addQueryItem("return_details", "true");
        q.addQueryItem("cursor", append ? m_cursor : QStringLiteral("*"));
        q.addQueryItem("match_all_tags", m_matchAll ? "true" : "false");
        q.addQueryItem("filetype", "0");
        int queryType = 3; // RankedByTrend
        switch (m_sort) {
        case MostPopular: queryType = m_days > 0 ? 3 : 0; break;
        case MostSubscribed: queryType = 9; break;   // RankedByTotalUniqueSubscriptions
        case TopRated: queryType = 0; break;         // RankedByVote
        case MostRecent: queryType = 1; break;       // RankedByPublicationDate
        case LastUpdated: queryType = 21; break;     // RankedByLastUpdatedDate
        case MostViewedLoaded: queryType = 3; break; // load trending, then sort by views client side
        case Relevance: queryType = 12; break;       // RankedByTextSearch
        }
        if (!m_search.trimmed().isEmpty()) {
            q.addQueryItem("search_text", m_search.trimmed());
            if (m_sort == MostPopular && m_days <= 0)
                queryType = 12;
        }
        q.addQueryItem("query_type", QString::number(queryType));
        if (queryType == 3)
            q.addQueryItem("days", QString::number(m_days > 0 ? m_days : 7));
    }
    setEncodedQuery(url, q);

    QNetworkRequest req(url);
    req.setTransferTimeout(20000);
    m_reply = m_nam.get(req);
    Q_EMIT loadingChanged();
    QNetworkReply *reply = m_reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, append] { onReply(reply, append); });
}

void WorkshopQuery::onReply(QNetworkReply *reply, bool append)
{
    reply->deleteLater();
    if (reply != m_reply)
        return;
    m_reply = nullptr;
    Q_EMIT loadingChanged();

    const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError) {
        if (http == 401 || http == 403)
            setError(tr("Steam rejected the API key (HTTP %1). Check it in Settings.").arg(http));
        else
            setError(tr("Couldn't reach Steam: %1").arg(SafeError(reply, http)));
        return;
    }
    const QJsonObject resp = QJsonDocument::fromJson(reply->readAll()).object().value("response").toObject();
    setError(QString());

    const bool skipPresets = m_hideUnplayable && !m_required.contains(QStringLiteral("Preset"), Qt::CaseInsensitive);
    const bool skipApps = m_hideUnplayable && !m_required.contains(QStringLiteral("Application"), Qt::CaseInsensitive);
    QList<QVariantMap> items;
    const QJsonArray raw = resp.value("publishedfiledetails").toArray();
    for (const auto &v : raw) {
        const QJsonObject o = v.toObject();
        if (o.value("result").toInt(1) != 1)
            continue;
        QVariantMap m = WorkshopApi::parseItem(o);
        if ((skipPresets && m["preset"].toBool())
            || (skipApps && m["type"].toString().compare(QLatin1String("Application"), Qt::CaseInsensitive) == 0))
            continue;
        m["installed"] = m_installed.contains(m["id"].toString());
        items << m;
    }
    if (m_sort == MostViewedLoaded)
        std::stable_sort(items.begin(), items.end(),
                         [](const QVariantMap &a, const QVariantMap &b) { return a["views"].toDouble() > b["views"].toDouble(); });

    m_total = resp.value("total").toInt();
    const QString prevCursor = m_cursor;
    m_cursor = resp.value("next_cursor").toString();
    m_lastRaw = raw.size();
    if (append && m_cursor == prevCursor) // Steam handed back the same page: the end
        m_cursor.clear();
    if (!m_creator.isEmpty()) {
        if (append)
            ++m_page;
        m_cursor = items.isEmpty() ? QString() : QStringLiteral("page");
    }

    if (append) {
        if (!items.isEmpty()) {
            beginInsertRows({}, m_items.size(), m_items.size() + items.size() - 1);
            m_items << items;
            endInsertRows();
        } else if (raw.isEmpty()) {
            m_cursor.clear();
        } else if (!m_cursor.isEmpty()) {
            // every item on this page was left out by a filter: fetch the next page
            QMetaObject::invokeMethod(this, [this] { loadMore(); }, Qt::QueuedConnection);
        }
    } else {
        beginResetModel();
        m_items = items;
        endResetModel();
    }
    Q_EMIT countChanged();
    fetchNames();
}

void WorkshopQuery::fetchNames()
{
    const QString key = MuralConfig::instance()->steamApiKey().trimmed();
    QStringList missing;
    for (const QVariantMap &m : std::as_const(m_items)) {
        const QString c = m["creator"].toString();
        if (!c.isEmpty() && !WorkshopApi::nameCache().contains(c) && !missing.contains(c))
            missing << c;
        if (missing.size() >= 100)
            break;
    }
    if (missing.isEmpty() || key.isEmpty())
        return;
    QUrl url(kApi + "/ISteamUser/GetPlayerSummaries/v2/");
    QUrlQuery q;
    q.addQueryItem("key", key);
    q.addQueryItem("steamids", missing.join(','));
    setEncodedQuery(url, q);
    QNetworkReply *r = m_nam.get(QNetworkRequest(url));
    connect(r, &QNetworkReply::finished, this, [this, r, missing] {
        r->deleteLater();
        const QJsonArray players = QJsonDocument::fromJson(r->readAll()).object().value("response").toObject().value("players").toArray();
        for (const auto &p : players) {
            const QJsonObject o = p.toObject();
            WorkshopApi::nameCache().insert(o.value("steamid").toString(), o.value("personaname").toString());
        }
        for (const QString &id : missing)
            if (!WorkshopApi::nameCache().contains(id))
                WorkshopApi::nameCache().insert(id, QString());
        if (!m_items.isEmpty())
            Q_EMIT dataChanged(index(0), index(m_items.size() - 1), {CreatorNameRole});
    });
}

void WorkshopQuery::refreshInstalled()
{
    m_installed.clear();
    for (const QString &dir : SteamPaths::workshopContentDirs()) {
        QDir d(dir);
        for (const QString &e : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            if (QFile::exists(d.absoluteFilePath(e + "/project.json")))
                m_installed.insert(e);
    }
    for (QVariantMap &m : m_items)
        m["installed"] = m_installed.contains(m["id"].toString());
    if (!m_items.isEmpty())
        Q_EMIT dataChanged(index(0), index(m_items.size() - 1), {InstalledRole});
}

int WorkshopQuery::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_items.size();
}

QVariant WorkshopQuery::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size())
        return {};
    const QVariantMap &m = m_items[index.row()];
    switch (role) {
    case Qt::DisplayRole:
    case TitleRole: return m["title"];
    case IdRole: return m["id"];
    case PreviewRole: return m["preview"];
    case CreatorRole: return m["creator"];
    case CreatorNameRole: return WorkshopApi::nameCache().value(m["creator"].toString());
    case SubscriptionsRole: return m["subscriptions"];
    case FavoritedRole: return m["favorited"];
    case ViewsRole: return m["views"];
    case VotesUpRole: return m["votesUp"];
    case VotesDownRole: return m["votesDown"];
    case ScoreRole: return m["score"];
    case FileSizeRole: return m["fileSize"];
    case CreatedRole: return m["created"];
    case UpdatedRole: return m["updated"];
    case TagsRole: return m["tags"];
    case TypeRole: return m["type"];
    case RatingRole: return m["contentRating"];
    case ResolutionRole: return m["resolution"];
    case DescriptionRole: return m["description"];
    case InstalledRole: return m["installed"];
    case MatureRole: return m["mature"];
    }
    return {};
}

QHash<int, QByteArray> WorkshopQuery::roleNames() const
{
    return {
        {IdRole, "itemId"}, {TitleRole, "title"}, {PreviewRole, "preview"}, {CreatorRole, "creator"},
        {CreatorNameRole, "creatorName"}, {SubscriptionsRole, "subscriptions"}, {FavoritedRole, "favorited"},
        {ViewsRole, "views"}, {VotesUpRole, "votesUp"}, {VotesDownRole, "votesDown"}, {ScoreRole, "score"},
        {FileSizeRole, "fileSize"}, {CreatedRole, "created"}, {UpdatedRole, "updated"}, {TagsRole, "tags"},
        {TypeRole, "type"}, {RatingRole, "contentRating"}, {ResolutionRole, "resolution"},
        {DescriptionRole, "description"}, {InstalledRole, "installed"}, {MatureRole, "mature"},
    };
}

QVariantMap WorkshopQuery::get(int row) const
{
    if (row < 0 || row >= m_items.size())
        return {};
    QVariantMap m = m_items[row];
    m["creatorName"] = WorkshopApi::nameCache().value(m["creator"].toString());
    return m;
}

// ======================================================================================

WorkshopApi::WorkshopApi(QObject *parent)
    : QObject(parent)
{
}

void WorkshopApi::fetchDetails(const QString &id)
{
    const QString key = MuralConfig::instance()->steamApiKey().trimmed();
    if (key.isEmpty()) {
        Q_EMIT detailsFailed(id, tr("No Steam Web API key"));
        return;
    }
    QUrl url(kApi + "/IPublishedFileService/GetDetails/v1/");
    QUrlQuery q;
    q.addQueryItem("key", key);
    q.addQueryItem("publishedfileids[0]", id);
    q.addQueryItem("includetags", "true");
    q.addQueryItem("includevotes", "true");
    q.addQueryItem("includeadditionalpreviews", "false");
    q.addQueryItem("short_description", "false");
    setEncodedQuery(url, q);
    QNetworkReply *r = m_nam.get(QNetworkRequest(url));
    connect(r, &QNetworkReply::finished, this, [this, r, id] {
        r->deleteLater();
        if (r->error() != QNetworkReply::NoError) {
            Q_EMIT detailsFailed(id, SafeError(r, r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()));
            return;
        }
        const QJsonArray arr = QJsonDocument::fromJson(r->readAll()).object().value("response").toObject().value("publishedfiledetails").toArray();
        if (arr.isEmpty()) {
            Q_EMIT detailsFailed(id, tr("Not found"));
            return;
        }
        QVariantMap m = parseItem(arr.first().toObject());
        m["creatorName"] = nameCache().value(m["creator"].toString());
        m["installed"] = isInstalled(id);
        Q_EMIT detailsReady(id, m);
    });
}

QVariantList WorkshopApi::tagCategories() const
{
    auto cat = [](const QString &name, const QStringList &tags, bool single = false) {
        return QVariantMap{{"name", name}, {"tags", tags}, {"single", single}};
    };
    return {
        cat("Type", kTypes),
        cat("Age rating", kRatings),
        cat("Resolution", kResolutions),
        cat("Genre", {"Abstract", "Animal", "Anime", "Cartoon", "CGI", "Cyberpunk", "Fantasy", "Game", "Girls", "Guys",
                      "Landscape", "Medieval", "Memes", "MMD", "Music", "Nature", "Pixel art", "Relaxing", "Retro",
                      "Sci-Fi", "Sports", "Technology", "Television", "Vehicle", "Unspecified"}),
        cat("Miscellaneous", {"Approved", "Audio responsive", "Customizable", "3D", "HDR", "Media Integration",
                              "Video Texture", "Puppet Warp", "User Shortcut"}),
    };
}

QString WorkshopApi::bbcodeToHtml(const QString &bbcode) const
{
    QString s = bbcode.toHtmlEscaped();
    auto rx = [](const char *p) { return QRegularExpression(QString::fromLatin1(p), QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption); };
    s.replace(rx("\\[img\\].*?\\[/img\\]"), QString());
    s.replace(rx("\\[url=([^\\]]+)\\](.*?)\\[/url\\]"), "<a href=\"\\1\">\\2</a>");
    s.replace(rx("\\[url\\](.*?)\\[/url\\]"), "<a href=\"\\1\">\\1</a>");
    s.replace(rx("\\[h[1-3]\\](.*?)\\[/h[1-3]\\]"), "<b><big>\\1</big></b>");
    for (const char *t : {"b", "i", "u", "s"})
        s.replace(rx(QStringLiteral("\\[%1\\](.*?)\\[/%1\\]").arg(QLatin1String(t)).toLatin1().constData()),
                  QStringLiteral("<%1>\\1</%1>").arg(QLatin1String(t)));
    s.replace(rx("\\[\\*\\]"), "• ");
    s.replace(rx("\\[/?(list|olist|quote|code|spoiler|noparse|table|tr|td|th|hr)[^\\]]*\\]"), QString());
    s.replace('\n', "<br>");
    return s;
}

QString WorkshopApi::formatBytes(double bytes) const
{
    return bytes > 0 ? QLocale().formattedDataSize(qint64(bytes)) : QStringLiteral("—");
}

QString WorkshopApi::formatCount(double n) const
{
    if (n >= 1e6)
        return QString::number(n / 1e6, 'f', 1) + "M";
    if (n >= 1e3)
        return QString::number(n / 1e3, 'f', 1) + "K";
    return QString::number(qint64(n));
}

void WorkshopApi::openInSteam(const QString &id) const
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("steam://url/CommunityFilePage/") + id));
}

void WorkshopApi::openInBrowser(const QString &id) const
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://steamcommunity.com/sharedfiles/filedetails/?id=") + id));
}

void WorkshopApi::openSteamApiKeyPage() const
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://steamcommunity.com/dev/apikey")));
}

bool WorkshopApi::steamRunning() const
{
    // the Steam client's main process is called "steam" (native, Flatpak and Snap alike)
    const QDir proc(QStringLiteral("/proc"));
    const uint uid = getuid();
    for (const QString &pid : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool num = false;
        pid.toUInt(&num);
        if (!num)
            continue;
        QFile comm(QStringLiteral("/proc/%1/comm").arg(pid));
        if (!comm.open(QIODevice::ReadOnly))
            continue;
        const QByteArray name = comm.readAll().trimmed();
        if (name != "steam" && name != "steamwebhelper")
            continue;
        if (QFileInfo(QStringLiteral("/proc/") + pid).ownerId() == uid)
            return true;
    }
    return false;
}

bool WorkshopApi::startSteam() const
{
    // -silent: start in the tray, no window popping up
    if (!QStandardPaths::findExecutable(QStringLiteral("steam")).isEmpty()
        && QProcess::startDetached(QStringLiteral("steam"), {QStringLiteral("-silent")}))
        return true;
    if (!QStandardPaths::findExecutable(QStringLiteral("flatpak")).isEmpty()
        && QProcess::startDetached(QStringLiteral("flatpak"), {QStringLiteral("run"), QStringLiteral("com.valvesoftware.Steam"), QStringLiteral("-silent")}))
        return true;
    return QDesktopServices::openUrl(QUrl(QStringLiteral("steam://open/main")));
}

bool WorkshopApi::isInstalled(const QString &id) const
{
    return !installedPath(id).isEmpty();
}

QString WorkshopApi::installedPath(const QString &id) const
{
    for (const QString &dir : SteamPaths::workshopContentDirs())
        if (QFile::exists(dir + "/" + id + "/project.json"))
            return dir + "/" + id;
    return {};
}
