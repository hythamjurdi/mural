#include "mural.h"
#include <QSaveFile>
#include <QDebug>
#include "drmglobal.h"
#include "muralconfig.h"
#include "muralservice.h"
#include "projectinfo.h"
#include "renderer.h"
#include "steampaths.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLibraryInfo>
#include <QJsonObject>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>
#include <QWaylandCompositor>

#include <unistd.h>

#ifndef MURAL_LIBEXEC_DIR
#define MURAL_LIBEXEC_DIR "/usr/lib/mural"
#endif

static QString propsDir()
{
    const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/mural/properties";
    QDir().mkpath(d);
    return d;
}

Mural *Mural::instance()
{
    static Mural *s = new Mural(QCoreApplication::instance());
    return s;
}

Mural *Mural::create(QQmlEngine *, QJSEngine *)
{
    auto *m = instance();
    QJSEngine::setObjectOwnership(m, QJSEngine::CppOwnership);
    return m;
}

Mural::Mural(QObject *parent)
    : QObject(parent)
{
    m_watcher.addPath(propsDir());
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        // Edits from another process (e.g. the app): notify everyone, cheap.
        Q_EMIT userPropertiesChanged(QString());
    });
}

QVariantMap Mural::readProject(const QString &path) const
{
    return Projects::read(path).toMap();
}

QString Mural::propsFile(const QString &id) const
{
    QString safe = id;
    safe.replace('/', '_');
    return propsDir() + "/" + safe + ".json";
}

QVariantMap Mural::userProperties(const QString &wallpaperId) const
{
    QFile f(propsFile(wallpaperId));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object().toVariantMap();
}

void Mural::setUserProperty(const QString &wallpaperId, const QString &key, const QVariant &value)
{
    QVariantMap m = userProperties(wallpaperId);
    if (m.value(key) == value)
        return;
    m[key] = value;
    {
        // written whole and closed before anyone is told, so a reader never sees a half-written
        // (empty) file: that used to undo the change and every later one
        QSaveFile f(propsFile(wallpaperId));
        if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(QJsonObject::fromVariantMap(m)).toJson()) < 0 || !f.commit()) {
            qWarning() << "mural: cannot save wallpaper settings" << propsFile(wallpaperId);
            return;
        }
    }
    Q_EMIT userPropertiesChanged(wallpaperId);
}

void Mural::resetUserProperties(const QString &wallpaperId)
{
    QFile::remove(propsFile(wallpaperId));
    Q_EMIT userPropertiesChanged(wallpaperId);
}

void Mural::prepareCompositor()
{
    // Read by QWaylandCompositor::create(); set it just for that moment.
    if (qEnvironmentVariableIsEmpty("QT_WAYLAND_HARDWARE_INTEGRATION")) {
        QString integ = MuralConfig::instance()->bufferIntegration();
        // Automatic: Mural's own dmabuf plugin (linux-dmabuf version 4, which tells wallpaper
        // processes which GPU to use) everywhere but NVIDIA. Mesa 25.2+ finds the GPU only that
        // way; Qt's plugin is version 3, so on AMD/Intel wallpapers fell back to CPU rendering.
        // NVIDIA keeps Qt's plugin plus Mural's wl_drm announcement, which it has always used.
        if (integ.isEmpty() || integ == QLatin1String("auto") || integ == QLatin1String("linux-dmabuf-unstable-v1;wayland-egl")) {
            const DrmGlobal::Gpu gpu = DrmGlobal::detect();
            const bool ownPlugin = QFileInfo::exists(QLibraryInfo::path(QLibraryInfo::PluginsPath)
                                                     + QStringLiteral("/wayland-graphics-integration-server/mural-linux-dmabuf.so"));
            if (ownPlugin && !gpu.driver.startsWith(QLatin1String("nvidia")))
                integ = QStringLiteral("mural-linux-dmabuf;wayland-egl");
            else
                integ = QStringLiteral("linux-dmabuf-unstable-v1;wayland-egl");
            if (!gpu.renderNode.isEmpty() && qEnvironmentVariableIsEmpty("MURAL_DMABUF_DEVICE")) {
                qputenv("MURAL_DMABUF_DEVICE", gpu.renderNode.toUtf8()); // fallback for the plugin
                m_deviceSetByUs = true;
            }
        }
        qputenv("QT_WAYLAND_HARDWARE_INTEGRATION", integ.toUtf8());
        DrmGlobal::setActiveIntegration(integ);
        m_envSetByUs = true;
    }
    // NVIDIA's EGL has no eglBindWaylandDisplayWL; without this Qt gives up on dmabuf entirely.
    if (qEnvironmentVariableIsEmpty("QT_WAYLAND_IGNORE_BIND_DISPLAY")) {
        qputenv("QT_WAYLAND_IGNORE_BIND_DISPLAY", "1");
        m_ignoreBindSetByUs = true;
    }
}

bool Mural::installDrmGlobal(QObject *compositor)
{
    return DrmGlobal::install(qobject_cast<QWaylandCompositor *>(compositor));
}

QVariantMap Mural::gpuInfo() const
{
    return DrmGlobal::info();
}

void Mural::finishCompositor()
{
    // Don't leak the variable into apps plasmashell launches later.
    if (m_envSetByUs) {
        m_lastIntegration = QString::fromUtf8(qgetenv("QT_WAYLAND_HARDWARE_INTEGRATION"));
        qunsetenv("QT_WAYLAND_HARDWARE_INTEGRATION");
        m_envSetByUs = false;
    }
    if (m_ignoreBindSetByUs) {
        qunsetenv("QT_WAYLAND_IGNORE_BIND_DISPLAY");
        m_ignoreBindSetByUs = false;
    }
    if (m_deviceSetByUs) {
        qunsetenv("MURAL_DMABUF_DEVICE");
        m_deviceSetByUs = false;
    }
}

QString Mural::newSocketName(const QString &screenName) const
{
    QString s = screenName;
    s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")), QStringLiteral("_"));
    return QStringLiteral("mural-%1-%2-%3").arg(s).arg(getpid()).arg(QUuid::createUuid().toString(QUuid::Id128).left(6));
}

bool Mural::hasExecutable(const QString &name) const
{
    return !QStandardPaths::findExecutable(name).isEmpty();
}

QVariantMap Mural::environment() const
{
    const QString web = QFileInfo::exists(QStringLiteral(MURAL_LIBEXEC_DIR "/mural-web"))
        ? QStringLiteral(MURAL_LIBEXEC_DIR "/mural-web")
        : QStandardPaths::findExecutable(QStringLiteral("mural-web"));
    return {
        {"steamRoots", SteamPaths::steamRoots()},
        {"libraries", SteamPaths::libraryFolders()},
        {"workshopDirs", SteamPaths::workshopContentDirs()},
        {"wallpaperEngineDir", SteamPaths::wallpaperEngineInstallDir()},
        {"assetsDir", SteamPaths::assetsDir()},
        {"projectRoots", SteamPaths::projectRoots()},
        {"mpv", QStandardPaths::findExecutable(QStringLiteral("mpv"))},
        {"sceneRenderer", QStandardPaths::findExecutable(MuralConfig::instance()->sceneRendererBinary())},
        {"webHelper", web},
        {"pactl", QStandardPaths::findExecutable(QStringLiteral("pactl"))},
        {"parec", QStandardPaths::findExecutable(QStringLiteral("parec"))},
        {"bufferIntegration", m_lastIntegration},
        {"configFile", MuralConfig::instance()->configFile()},
        {"gpu", DrmGlobal::info()},
        {"kdeSceneRenderer", Renderer::kdeSceneRendererAvailable()},
    };
}

QString Mural::snapshotPath(const QString &screenName) const
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/mural";
    QDir().mkpath(dir);
    QString s = screenName;
    s.replace('/', '_');
    return dir + "/last-frame-" + s + ".jpg";
}

bool Mural::fileExists(const QString &pathOrUrl) const
{
    return QFileInfo::exists(toLocalFile(pathOrUrl));
}

QString Mural::toLocalFile(const QString &url) const
{
    return url.startsWith(QLatin1String("file:")) ? QUrl(url).toLocalFile() : url;
}

QString Mural::toUrl(const QString &path) const
{
    if (path.isEmpty() || path.contains(QLatin1String("://")))
        return path;
    return QUrl::fromLocalFile(path).toString();
}

QString Mural::formatBytes(double bytes) const
{
    if (bytes < 0)
        return QStringLiteral("n/a");
    return QLocale().formattedDataSize(qint64(bytes), 1);
}

double Mural::cardVram() const
{
    return Renderer::cardVram();
}

bool Mural::isNvidia() const
{
    return QFile::exists(QStringLiteral("/proc/driver/nvidia/version"));
}

QVariantMap Mural::wallpaperMemory() const
{
    double pss = 0, gpu = 0;
    int n = 0;
    bool anyGpu = false;
    for (ScreenController *c : MuralService::instance()->screens()) {
        if (!c)
            continue;
        const QVariantMap m = c->property("memory").toMap();
        if (!m.contains(QStringLiteral("pss")))
            continue;
        pss += m.value(QStringLiteral("pss")).toDouble();
        const double g = m.value(QStringLiteral("gpu"), -1).toDouble();
        if (g >= 0) {
            gpu += g;
            anyGpu = true;
        }
        ++n;
    }
    return {{QStringLiteral("pss"), pss}, {QStringLiteral("gpu"), anyGpu ? gpu : -1.0}, {QStringLiteral("screens"), n}};
}

QColor Mural::weColor(const QVariant &value) const
{
    const QStringList parts = value.toString().split(' ', Qt::SkipEmptyParts);
    if (parts.size() >= 3) {
        const double r = parts[0].toDouble(), g = parts[1].toDouble(), b = parts[2].toDouble();
        if (r <= 1.0 && g <= 1.0 && b <= 1.0)
            return QColor::fromRgbF(float(r), float(g), float(b));
        return QColor(int(r), int(g), int(b));
    }
    return QColor(value.toString());
}

QString Mural::toWeColor(const QColor &c) const
{
    return QStringLiteral("%1 %2 %3").arg(c.redF(), 0, 'f', 5).arg(c.greenF(), 0, 'f', 5).arg(c.blueF(), 0, 'f', 5);
}

bool Mural::syncLockScreen(const QString &imagePath)
{
    const QString kwrite = QStandardPaths::findExecutable(QStringLiteral("kwriteconfig6"));
    if (kwrite.isEmpty() || !QFileInfo::exists(imagePath))
        return false;
    // Back up the lock screen config once before Mural ever touches it.
    const QString cfg = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/kscreenlockerrc";
    const QString backup = cfg + ".mural-backup";
    if (QFileInfo::exists(cfg) && !QFileInfo::exists(backup))
        QFile::copy(cfg, backup);

    const QString stable = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/mural/lockscreen.jpg";
    QDir().mkpath(QFileInfo(stable).absolutePath());
    QFile::remove(stable);
    QFile::copy(imagePath, stable);
    QProcess::execute(kwrite, {"--file", "kscreenlockerrc", "--group", "Greeter", "--key", "WallpaperPlugin", "org.kde.image"});
    QProcess::execute(kwrite, {"--file", "kscreenlockerrc", "--group", "Greeter", "--group", "Wallpaper", "--group",
                               "org.kde.image", "--group", "General", "--key", "Image", QUrl::fromLocalFile(stable).toString()});
    return true;
}

void Mural::launchApp(const QString &page) const
{
    QStringList args;
    if (!page.isEmpty())
        args << "--page" << page;
    QString app = QStandardPaths::findExecutable(QStringLiteral("mural"));
    if (app.isEmpty())
        app = QCoreApplication::applicationDirPath() + "/mural";
    QProcess::startDetached(app, args);
}

void Mural::openUrl(const QString &url) const
{
    QDesktopServices::openUrl(QUrl(url));
}

void Mural::openFolder(const QString &path) const
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(toLocalFile(path)).isDir() ? toLocalFile(path)
                                                                                     : QFileInfo(toLocalFile(path)).absolutePath()));
}

bool Mural::copyToClipboard(const QString &text) const
{
    if (auto *c = QGuiApplication::clipboard()) {
        c->setText(text);
        return true;
    }
    return false;
}


QVariantMap Mural::installInfo() const
{
    QString id, like;
    QFile os(QStringLiteral("/etc/os-release"));
    if (os.open(QIODevice::ReadOnly)) {
        for (const QByteArray &l : os.readAll().split('\n')) {
            const QString line = QString::fromUtf8(l).trimmed();
            auto val = [&](const QString &k) { return line.mid(k.size() + 1).remove(QLatin1Char('"')).toLower(); };
            if (line.startsWith(QLatin1String("ID=")))
                id = val(QStringLiteral("ID"));
            else if (line.startsWith(QLatin1String("ID_LIKE=")))
                like = val(QStringLiteral("ID_LIKE"));
        }
    }
    auto anyDir = [](const QString &dir, const QString &pattern) {
        return !QDir(dir).entryList({pattern}, QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
    };
    QString method = QStringLiteral("source"), how;
    if (anyDir(QStringLiteral("/var/lib/pacman/local"), QStringLiteral("mural-git-*"))) {
        method = QStringLiteral("aur");
        how = tr("Update it like your other AUR packages (for example: yay -Syu).");
    } else if (anyDir(QStringLiteral("/var/lib/pacman/local"), QStringLiteral("mural-[0-9]*"))) {
        method = QStringLiteral("pacman");
        how = tr("Download the new package from the release page and install it with sudo pacman -U, or rebuild it from the source folder with makepkg -si.");
    } else if (QFileInfo::exists(QStringLiteral("/var/lib/dpkg/info/mural.list"))) {
        method = QStringLiteral("deb");
        how = tr("If you added Mural's repository, it arrives with your normal updates (Discover, or sudo apt update && sudo apt upgrade). Otherwise install the new .deb from the release page.");
    } else if (QFileInfo::exists(QStringLiteral("/usr/share/licenses/mural")) && (id == QLatin1String("fedora") || like.contains(QLatin1String("fedora")) || like.contains(QLatin1String("rhel")))) {
        method = QStringLiteral("rpm");
        how = tr("If you added Mural's repository, it arrives with your normal updates (Discover, or sudo dnf upgrade --refresh). Otherwise install the new .rpm from the release page.");
    } else {
        how = tr("Pull the new version (git pull) and rebuild it the way you installed it.");
    }
    return {{QStringLiteral("method"), method}, {QStringLiteral("distro"), id}, {QStringLiteral("how"), how}};
}
