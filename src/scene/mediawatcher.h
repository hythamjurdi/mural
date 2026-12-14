// SPDX-License-Identifier: GPL-2.0-or-later
// Follows the desktop's media players over MPRIS (D-Bus) and hands their state to scene
// scripts: Wallpaper Engine's media integration (song title, artist, play/pause) on Linux.
#pragma once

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
    explicit MediaWatcher(QObject *parent = nullptr);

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
    QHash<QString, QByteArray> m_artPixels; // album art for $mediaThumbnail, 512x512 RGBA
    QString m_artShown;
    QString m_artPending;
};
