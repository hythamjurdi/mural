#pragma once
#include <QFileSystemWatcher>
#include <QObject>
#include <QQmlEngine>
#include <QSettings>
#include <QStringList>
#include <QVariant>

// Global settings shared by every screen and by the Mural app.
// Stored in ~/.config/mural/mural.conf. Per-screen settings live in Plasma's own config.
class MuralConfig : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

#define MURAL_SETTING(type, name, setter, key, def)                                                                      \
public:                                                                                                                \
    type name() const { return m_settings->value(QStringLiteral(key), QVariant::fromValue<type>(def)).value<type>(); } \
    void setter(const type &v)                                                                                         \
    {                                                                                                                  \
        if (name() == v)                                                                                               \
            return;                                                                                                    \
        m_settings->setValue(QStringLiteral(key), QVariant::fromValue<type>(v));                                       \
        sync();                                                                                                        \
        Q_EMIT changed();                                                                                              \
    }

    Q_PROPERTY(QString steamApiKey READ steamApiKey WRITE setSteamApiKey NOTIFY changed)
    // Mural: the key lives in the desktop keyring (KDE Wallet...) rather than in mural.conf
    Q_PROPERTY(bool steamApiKeyInKeyring READ steamApiKeyInKeyring NOTIFY changed)
    Q_PROPERTY(QString steamRootOverride READ steamRootOverride WRITE setSteamRootOverride NOTIFY changed)
    Q_PROPERTY(QStringList extraFolders READ extraFolders WRITE setExtraFolders NOTIFY changed)
    Q_PROPERTY(QString sceneRendererBinary READ sceneRendererBinary WRITE setSceneRendererBinary NOTIFY changed)
    Q_PROPERTY(QString assetsDirOverride READ assetsDirOverride WRITE setAssetsDirOverride NOTIFY changed)
    Q_PROPERTY(bool showMature READ showMature WRITE setShowMature NOTIFY changed)
    Q_PROPERTY(bool showQuestionable READ showQuestionable WRITE setShowQuestionable NOTIFY changed)
    Q_PROPERTY(bool safeMode READ safeMode WRITE setSafeMode NOTIFY changed)
    // Mural: scene/video renderers locked down with Landlock (sandbox.cpp in mural-scene)
    Q_PROPERTY(bool lockdown READ lockdown WRITE setLockdown NOTIFY changed)
    Q_PROPERTY(QString bufferIntegration READ bufferIntegration WRITE setBufferIntegration NOTIFY changed)
    Q_PROPERTY(QStringList favorites READ favorites WRITE setFavorites NOTIFY changed)
    Q_PROPERTY(QStringList brokenWallpapers READ brokenWallpapers WRITE setBrokenWallpapers NOTIFY changed)
    Q_PROPERTY(int workshopPageSize READ workshopPageSize WRITE setWorkshopPageSize NOTIFY changed)
    Q_PROPERTY(bool animatedPreviews READ animatedPreviews WRITE setAnimatedPreviews NOTIFY changed)
    Q_PROPERTY(QString drmRenderNode READ drmRenderNode WRITE setDrmRenderNode NOTIFY changed)
    Q_PROPERTY(QString advertiseDrm READ advertiseDrm WRITE setAdvertiseDrm NOTIFY changed)
    Q_PROPERTY(QVariantMap screenNicknames READ screenNicknames WRITE setScreenNicknames NOTIFY changed)
    Q_PROPERTY(QString configFile READ configFile CONSTANT)

public:
    // Mural: kept in the desktop keyring when one is open (moved there from mural.conf the first
    // time it is read); in mural.conf (readable by this user only) otherwise. Loaded on first use,
    // so processes that never need it (plasmashell) never talk to the keyring.
    QString steamApiKey() const;
    void setSteamApiKey(const QString &v);
    bool steamApiKeyInKeyring() const
    {
        steamApiKey();
        return m_keyInKeyring;
    }
    MURAL_SETTING(QString, steamRootOverride, setSteamRootOverride, "Steam/RootOverride", QString())
    MURAL_SETTING(QStringList, extraFolders, setExtraFolders, "Library/ExtraFolders", QStringList())
    MURAL_SETTING(QString, sceneRendererBinary, setSceneRendererBinary, "Render/SceneRenderer", QStringLiteral("linux-wallpaperengine"))
    MURAL_SETTING(QString, assetsDirOverride, setAssetsDirOverride, "Render/AssetsDir", QString())
    MURAL_SETTING(bool, showMature, setShowMature, "Content/ShowMature", false)
    MURAL_SETTING(bool, showQuestionable, setShowQuestionable, "Content/ShowQuestionable", true)
    MURAL_SETTING(bool, safeMode, setSafeMode, "Render/SafeMode", false)
    MURAL_SETTING(bool, lockdown, setLockdown, "Render/Lockdown", true)
    MURAL_SETTING(QString, bufferIntegration, setBufferIntegration, "Render/BufferIntegration",
                  QStringLiteral("linux-dmabuf-unstable-v1;wayland-egl"))
    MURAL_SETTING(QStringList, favorites, setFavorites, "Library/Favorites", QStringList())
    MURAL_SETTING(QStringList, brokenWallpapers, setBrokenWallpapers, "Render/Broken", QStringList())
    MURAL_SETTING(int, workshopPageSize, setWorkshopPageSize, "Workshop/PageSize", 30)
    MURAL_SETTING(bool, animatedPreviews, setAnimatedPreviews, "Workshop/AnimatedPreviews", true)
    MURAL_SETTING(QString, drmRenderNode, setDrmRenderNode, "Render/DrmRenderNode", QString())
    MURAL_SETTING(QString, advertiseDrm, setAdvertiseDrm, "Render/AdvertiseDrm", QStringLiteral("auto"))
    MURAL_SETTING(QVariantMap, screenNicknames, setScreenNicknames, "Screens/Nicknames", QVariantMap())
#undef MURAL_SETTING

public:
    static MuralConfig *instance();
    static MuralConfig *create(QQmlEngine *, QJSEngine *);

    QString configFile() const { return m_settings->fileName(); }

    Q_INVOKABLE bool isFavorite(const QString &id) const { return favorites().contains(id); }
    Q_INVOKABLE void toggleFavorite(const QString &id);
    Q_INVOKABLE bool isBroken(const QString &id) const { return brokenWallpapers().contains(id); }
    Q_INVOKABLE void markBroken(const QString &id);
    Q_INVOKABLE void clearBroken(const QString &id = QString());
    // Monitor nicknames ("DP-3" -> "Left ultrawide")
    Q_INVOKABLE QString displayName(const QString &screen) const;
    Q_INVOKABLE void setNickname(const QString &screen, const QString &nickname);

Q_SIGNALS:
    void changed();

private:
    explicit MuralConfig(QObject *parent = nullptr);
    void sync();
    void reload();

    QSettings *m_settings;
    QFileSystemWatcher m_watcher;
    bool m_writing = false;
    void loadKey() const;
    mutable bool m_keyLoaded = false;
    mutable bool m_keyInKeyring = false;
    mutable QString m_key;
};
