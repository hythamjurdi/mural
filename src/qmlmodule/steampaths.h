#pragma once
#include <QString>
#include <QStringList>

// Locates Steam, its library folders, Wallpaper Engine's install and its workshop content.
namespace SteamPaths {
constexpr const char *WallpaperEngineAppId = "431960";

QStringList steamRoots();                 // existing Steam install roots
QStringList libraryFolders();             // every Steam library (parsed from libraryfolders.vdf)
QString wallpaperEngineInstallDir();      // .../steamapps/common/wallpaper_engine (or empty)
QString assetsDir();                      // .../wallpaper_engine/assets (needed for scenes)
QStringList workshopContentDirs();        // .../steamapps/workshop/content/431960
QStringList projectRoots();               // every folder that contains wallpaper project folders
QString importedDir();                    // ~/.local/share/mural/imported
}
