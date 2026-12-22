// SPDX-License-Identifier: GPL-2.0-or-later
#include "mediawatcher.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDateTime>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrl>
#include <algorithm>
#include <cmath>


namespace
{
const QString kPrefix = QStringLiteral("org.mpris.MediaPlayer2.");
const QString kPath = QStringLiteral("/org/mpris/MediaPlayer2");
const QString kPlayer = QStringLiteral("org.mpris.MediaPlayer2.Player");
const QString kProps = QStringLiteral("org.freedesktop.DBus.Properties");

QString vec(double r, double g, double b)
{
    return QStringLiteral("%1 %2 %3").arg(r, 0, 'f', 4).arg(g, 0, 'f', 4).arg(b, 0, 'f', 4);
}

// The cover's main colours: the most common colour, then the most common ones that differ
// clearly from those before them; text and high-contrast colours readable on the main one.
QJsonObject coverColors(const QImage &src)
{
    QJsonObject o;
    if (src.isNull())
        return o;
    const QImage img = src.convertToFormat(QImage::Format_RGBA8888).scaled(64, 64, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    struct Bin {
        double r = 0, g = 0, b = 0;
        int n = 0;
    };
    std::vector<Bin> bins(4096);
    for (int y = 0; y < img.height(); ++y) {
        const uchar *line = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            const uchar *px = line + x * 4;
            if (px[3] < 128)
                continue;
            Bin &bin = bins[(px[0] >> 4) << 8 | (px[1] >> 4) << 4 | (px[2] >> 4)];
            bin.r += px[0] / 255.0;
            bin.g += px[1] / 255.0;
            bin.b += px[2] / 255.0;
            bin.n++;
        }
    }
    std::vector<Bin> sorted;
    for (const Bin &b : bins)
        if (b.n > 0)
            sorted.push_back({b.r / b.n, b.g / b.n, b.b / b.n, b.n});
    std::sort(sorted.begin(), sorted.end(), [](const Bin &a, const Bin &b) { return a.n > b.n; });
    if (sorted.empty())
        return o;
    std::vector<Bin> picked{sorted.front()};
    for (const Bin &c : sorted) {
        if (picked.size() >= 3)
            break;
        bool far = true;
        for (const Bin &p : picked)
            far &= std::sqrt((c.r - p.r) * (c.r - p.r) + (c.g - p.g) * (c.g - p.g) + (c.b - p.b) * (c.b - p.b)) > 0.25;
        if (far)
            picked.push_back(c);
    }
    while (picked.size() < 3)
        picked.push_back(picked.back());
    const Bin &p = picked[0];
    const double lum = 0.2126 * p.r + 0.7152 * p.g + 0.0722 * p.b;
    o[QStringLiteral("primaryColor")] = vec(p.r, p.g, p.b);
    o[QStringLiteral("secondaryColor")] = vec(picked[1].r, picked[1].g, picked[1].b);
    o[QStringLiteral("tertiaryColor")] = vec(picked[2].r, picked[2].g, picked[2].b);
    o[QStringLiteral("textColor")] = lum > 0.5 ? vec(0, 0, 0) : vec(1, 1, 1);
    o[QStringLiteral("highContrastColor")] = lum > 0.5 ? vec(0, 0, 0) : vec(1, 1, 1);
    return o;
}

QVariantMap getAll(const QString &service)
{
    QDBusMessage call = QDBusMessage::createMethodCall(service, kPath, kProps, QStringLiteral("GetAll"));
    call << kPlayer;
    QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 300);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
        return {};
    return qdbus_cast<QVariantMap>(reply.arguments().constFirst());
}

QVariantMap toMap(const QVariant &v)
{
    if (v.canConvert<QDBusArgument>())
        return qdbus_cast<QVariantMap>(v.value<QDBusArgument>());
    return v.toMap();
}

QString joined(const QVariant &v)
{
    if (v.canConvert<QStringList>())
        return v.toStringList().join(QStringLiteral(", "));
    return v.toString();
}
} // namespace

MediaWatcher::MediaWatcher(int artSize, QObject *parent)
    : QObject(parent)
    , m_artSize(artSize)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(150);
    connect(&m_debounce, &QTimer::timeout, this, &MediaWatcher::refresh);
    m_poll.setInterval(1000);
    connect(&m_poll, &QTimer::timeout, this, &MediaWatcher::refresh);

    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;
    // any player's property change, and players appearing or quitting
    bus.connect(QString(), kPath, kProps, QStringLiteral("PropertiesChanged"), this, SLOT(scheduleRefresh()));
    // a jump in the song (Position changes aren't announced otherwise): re-read right away
    bus.connect(QString(), kPath, kPlayer, QStringLiteral("Seeked"), this, SLOT(refresh()));
    bus.connect(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                QStringLiteral("org.freedesktop.DBus"), QStringLiteral("NameOwnerChanged"), this, SLOT(scheduleRefresh()));
    refresh();
}

void MediaWatcher::scheduleRefresh()
{
    m_debounce.start();
}

void MediaWatcher::refresh()
{
    auto bus = QDBusConnection::sessionBus();
    QStringList players;
    if (bus.isConnected() && bus.interface()) {
        const QStringList names = bus.interface()->registeredServiceNames().value();
        for (const QString &n : names)
            if (n.startsWith(kPrefix))
                players << n;
    }

    // the player that is playing wins; otherwise a paused one; otherwise nothing
    QVariantMap chosen;
    QString chosenState = QStringLiteral("stopped");
    // (a browser can show up twice: its own entry, often without a cover, and the Plasma
    // browser integration's with one; the one with a cover wins)
    auto hasArt = [](const QVariantMap &props) {
        return !toMap(props.value(QStringLiteral("Metadata"))).value(QStringLiteral("mpris:artUrl")).toString().isEmpty();
    };
    for (const QString &p : std::as_const(players)) {
        const QVariantMap props = getAll(p);
        const QString status = props.value(QStringLiteral("PlaybackStatus")).toString();
        if (status == QLatin1String("Playing")) {
            if (chosenState == QLatin1String("playing") && (hasArt(chosen) || !hasArt(props)))
                continue;
            chosen = props;
            chosenState = QStringLiteral("playing");
            if (hasArt(props))
                break;
            continue;
        }
        if (status == QLatin1String("Paused") && chosenState == QLatin1String("stopped")) {
            chosen = props;
            chosenState = QStringLiteral("paused");
        }
    }

    QJsonObject o;
    o[QStringLiteral("state")] = chosenState;
    if (!chosen.isEmpty()) {
        const QVariantMap md = toMap(chosen.value(QStringLiteral("Metadata")));
        o[QStringLiteral("title")] = md.value(QStringLiteral("xesam:title")).toString();
        o[QStringLiteral("artist")] = joined(md.value(QStringLiteral("xesam:artist")));
        o[QStringLiteral("album")] = md.value(QStringLiteral("xesam:album")).toString();
        o[QStringLiteral("albumArtist")] = joined(md.value(QStringLiteral("xesam:albumArtist")));
        o[QStringLiteral("genres")] = QJsonArray::fromStringList(md.value(QStringLiteral("xesam:genre")).toStringList());
        o[QStringLiteral("duration")] = md.value(QStringLiteral("mpris:length")).toLongLong() / 1e6;
        o[QStringLiteral("position")] = chosen.value(QStringLiteral("Position")).toLongLong() / 1e6;
        o[QStringLiteral("rate")] = chosen.contains(QStringLiteral("Rate")) ? chosen.value(QStringLiteral("Rate")).toDouble() : 1.0;
        const QString art = md.value(QStringLiteral("mpris:artUrl")).toString();
        // the picture itself, for wallpapers that show the album art
        if (art != m_artShown || (!art.isEmpty() && m_artPixels.contains(art) && m_artShown.isEmpty())) {
            if (auto px = m_artPixels.constFind(art); !art.isEmpty() && px != m_artPixels.constEnd()) {
                Q_EMIT artChanged(*px);
                m_artShown = art;
            } else if (art.isEmpty() || m_artColors.contains(art)) {
                Q_EMIT artChanged(QImage()); // no art, or it could not be loaded
                m_artShown = art;
            }
        }
        if (!art.isEmpty()) {
            if (auto it = m_artColors.constFind(art); it != m_artColors.constEnd()) {
                if (!it->isEmpty())
                    o[QStringLiteral("thumbnail")] = *it;
            } else {
                fetchArt(art);
            }
        }
    }
    const QString json = QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
    if (chosenState == QLatin1String("playing")) {
        if (!m_poll.isActive())
            m_poll.start();
    } else {
        m_poll.stop();
    }
    if (json == m_last)
        return;
    m_last = json;
    Q_EMIT mediaChanged(json);
}

void MediaWatcher::fetchArt(const QString &art)
{
    if (art == m_artPending)
        return;
    const QUrl url(art);
    auto done = [this, art](const QImage &img) {
        // players (Firefox) can name the cover file before they've written it: try again a
        // few times before giving up on it
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (img.isNull() && !m_artTries.contains(art))
            m_artTries.insert(art, now);
        if (img.isNull() && now - m_artTries.value(art) < 20000) {
            if (m_artPending == art)
                m_artPending.clear();
            QTimer::singleShot(1500, this, [this] {
                m_last.clear();
                scheduleRefresh();
            });
            return;
        }
        m_artTries.remove(art);
        if (m_artColors.size() > 64)
            m_artColors.clear();
        m_artColors.insert(art, coverColors(img));
        if (m_artPixels.size() > 8)
            m_artPixels.clear();
        if (!img.isNull()) {
            // fills the square like WE (cropped to the middle, not stretched)
            const int n = m_artSize;
            QImage sq = img.convertToFormat(QImage::Format_RGBA8888)
                            .scaled(n, n, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            sq = sq.copy((sq.width() - n) / 2, (sq.height() - n) / 2, n, n).convertToFormat(QImage::Format_RGBA8888);
            m_artPixels.insert(art, sq);
        }
        if (m_artPending == art)
            m_artPending.clear();
        m_last.clear();
        scheduleRefresh();
    };
    if (url.isLocalFile()) {
        done(QImage(url.toLocalFile()));
        return;
    }
    if (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https")) {
        m_artColors.insert(art, {});
        return;
    }
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    m_artPending = art;
    QNetworkRequest req(url);
    req.setTransferTimeout(8000);
    QNetworkReply *reply = m_net->get(req);
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
        reply->deleteLater();
        QImage img;
        if (reply->error() == QNetworkReply::NoError)
            img.loadFromData(reply->read(8 * 1024 * 1024));
        done(img);
    });
}
