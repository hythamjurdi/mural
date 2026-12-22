#pragma once
#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>
#include <QQmlEngine>
#include <QVariantMap>

// Misc helpers for QML: project reading, per-wallpaper user properties, compositor setup,
// environment checks, lock screen sync, launching the app.
class Mural : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString version READ version CONSTANT)

public:
    static Mural *instance();
    static Mural *create(QQmlEngine *, QJSEngine *);
    QString version() const { return QStringLiteral(MURAL_VERSION); }

    Q_INVOKABLE QVariantMap readProject(const QString &path) const;

    // User-edited values of a wallpaper's properties, shared by every screen showing it.
    Q_INVOKABLE QVariantMap userProperties(const QString &wallpaperId) const;
    Q_INVOKABLE void setUserProperty(const QString &wallpaperId, const QString &key, const QVariant &value);
    Q_INVOKABLE void resetUserProperties(const QString &wallpaperId);

    // Nested compositor plumbing
    Q_INVOKABLE void prepareCompositor();
    Q_INVOKABLE void finishCompositor();
    Q_INVOKABLE bool installDrmGlobal(QObject *compositor);
    Q_INVOKABLE QVariantMap gpuInfo() const;
    Q_INVOKABLE QString newSocketName(const QString &screenName) const;

    // Environment checks for the UI
    Q_INVOKABLE QVariantMap environment() const;
    // How this copy of Mural was installed, for the "update available" hint:
    // {method: "pacman"|"aur"|"deb"|"rpm"|"source", distro: os-release ID, how: what to do}
    Q_INVOKABLE QVariantMap installInfo() const;
    Q_INVOKABLE bool hasExecutable(const QString &name) const;

    Q_INVOKABLE QString snapshotPath(const QString &screenName) const;
    Q_INVOKABLE bool fileExists(const QString &pathOrUrl) const;
    Q_INVOKABLE QString toLocalFile(const QString &url) const;
    Q_INVOKABLE QString toUrl(const QString &path) const;
    Q_INVOKABLE QString formatBytes(double bytes) const;
    // RAM (PSS) and VRAM of every running wallpaper in this Plasma session, from each screen's
    // last measurement: {pss, gpu (-1 if unknown), screens (how many have a measurement)}
    Q_INVOKABLE QVariantMap wallpaperMemory() const;
    // Total video memory of the graphics card in bytes (0 = unknown), and whether it is NVIDIA
    Q_INVOKABLE double cardVram() const;
    Q_INVOKABLE bool isNvidia() const;

    // WE stores colours as "r g b" floats in 0..1
    Q_INVOKABLE QColor weColor(const QVariant &value) const;
    Q_INVOKABLE QString toWeColor(const QColor &c) const;

    // Lock screen: point KDE's lock screen at a still frame of the wallpaper (backs up first).
    Q_INVOKABLE bool syncLockScreen(const QString &imagePath);

    Q_INVOKABLE void launchApp(const QString &page = QString()) const;
    Q_INVOKABLE void openUrl(const QString &url) const;
    Q_INVOKABLE void openFolder(const QString &path) const;
    Q_INVOKABLE bool copyToClipboard(const QString &text) const;

Q_SIGNALS:
    void userPropertiesChanged(const QString &wallpaperId);

private:
    explicit Mural(QObject *parent = nullptr);
    QString propsFile(const QString &id) const;
    QFileSystemWatcher m_watcher;
    bool m_envSetByUs = false;
    bool m_ignoreBindSetByUs = false;
    bool m_deviceSetByUs = false;
    QString m_lastIntegration;
};
