// SPDX-License-Identifier: GPL-2.0-or-later
// Follows the desktop's media players over MPRIS (D-Bus) and hands their state to scene
// scripts: Wallpaper Engine's media integration (song title, artist, play/pause) on Linux.
#pragma once

#include <QImage>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <QJsonObject>
#include <QHash>

class QNetworkAccessManager;

class MediaWatcher : public QObject
{
    Q_OBJECT
public:
    // artSize: the album art is delivered as a square picture this big
    explicit MediaWatcher(int artSize = 512, QObject *parent = nullptr);

Q_SIGNALS:
    // what plays (Wallpaper Engine's media fields as JSON: state, title, artist, ..., thumbnail colours)
    void mediaChanged(const QString &json);
    // the album art as an artSize x artSize RGBA8888 picture; a null picture for none
    void artChanged(const QImage &art);

private Q_SLOTS:
    void scheduleRefresh();
    void refresh();

private:
    QTimer m_debounce;
    QTimer m_poll; // position isn't signalled, so poll it while something plays
    QString m_last;
    // album art colours (Wallpaper Engine's mediaThumbnailChanged), per cover URL
    void fetchArt(const QString &url);
    QNetworkAccessManager *m_net = nullptr;
    QHash<QString, QJsonObject> m_artColors;
    QHash<QString, qint64> m_artTries; // cover addresses that didn't load yet: since when
    QHash<QString, QImage> m_artPixels; // album art, artSize x artSize RGBA
    int m_artSize = 512;
    QString m_artShown;
    QString m_artPending;
};
