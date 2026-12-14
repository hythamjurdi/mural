#include "steampaths.h"
#include "muralconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

namespace SteamPaths {

static void addUnique(QStringList &list, const QString &path)
{
    if (path.isEmpty())
        return;
    const QString canon = QFileInfo(path).canonicalFilePath();
    if (!canon.isEmpty() && !list.contains(canon))
        list << canon;
}

QStringList steamRoots()
{
    QStringList roots;
    const QString override = MuralConfig::instance()->steamRootOverride();
    if (!override.isEmpty())
        addUnique(roots, override);

    const QString home = QDir::homePath();
    const QStringList candidates = {
        home + "/.local/share/Steam",
        home + "/.steam/steam",
        home + "/.steam/root",
        home + "/.var/app/com.valvesoftware.Steam/.local/share/Steam",
    };
    for (const QString &c : candidates) {
        if (QFileInfo::exists(c + "/steamapps"))
            addUnique(roots, c);
    }
    return roots;
}

QStringList libraryFolders()
{
    QStringList libs;
    static const QRegularExpression pathRe(QStringLiteral("\"path\"\\s+\"([^\"]+)\""));
    for (const QString &root : steamRoots()) {
        addUnique(libs, root);
        QFile vdf(root + "/steamapps/libraryfolders.vdf");
        if (!vdf.open(QIODevice::ReadOnly))
            continue;
        const QString text = QString::fromUtf8(vdf.readAll());
        auto it = pathRe.globalMatch(text);
        while (it.hasNext()) {
            QString p = it.next().captured(1);
            p.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
            if (QFileInfo::exists(p + "/steamapps"))
                addUnique(libs, p);
        }
    }
    return libs;
}

QString wallpaperEngineInstallDir()
{
    for (const QString &lib : libraryFolders()) {
        const QString dir = lib + "/steamapps/common/wallpaper_engine";
        if (QFileInfo::exists(dir))
            return dir;
    }
    return {};
}

QString assetsDir()
{
    const QString override = MuralConfig::instance()->assetsDirOverride();
    if (!override.isEmpty() && QFileInfo::exists(override))
        return override;
    const QString we = wallpaperEngineInstallDir();
    if (!we.isEmpty() && QFileInfo::exists(we + "/assets"))
        return we + "/assets";
    return {};
}

QStringList workshopContentDirs()
{
    QStringList dirs;
    for (const QString &lib : libraryFolders()) {
        const QString dir = lib + "/steamapps/workshop/content/" + WallpaperEngineAppId;
        if (QFileInfo::exists(dir))
            addUnique(dirs, dir);
    }
    return dirs;
}

QString importedDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/mural/imported";
    QDir().mkpath(dir);
    return dir;
}

QStringList projectRoots()
{
    QStringList roots = workshopContentDirs();
    const QString we = wallpaperEngineInstallDir();
    if (!we.isEmpty()) {
        addUnique(roots, we + "/projects/myprojects");
        addUnique(roots, we + "/projects/defaultprojects");
    }
    for (const QString &extra : MuralConfig::instance()->extraFolders())
        addUnique(roots, extra);
    addUnique(roots, importedDir());
    roots.removeAll(QString());
    return roots;
}

} // namespace SteamPaths
