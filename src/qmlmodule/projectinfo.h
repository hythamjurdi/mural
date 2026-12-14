#pragma once
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QUrl>

// A parsed Wallpaper Engine project (project.json) or a plain media file.
struct ProjectInfo {
    QString id;          // workshop id, or folder/file name
    QString path;        // folder (or file for imported media)
    QString title;
    QString type;        // "video" | "scene" | "web" | "application" | "preset" | "image" | "unknown"
    QString entryFile;   // absolute path to the file to play/open
    QString preview;     // absolute path to the preview (gif/jpg/png) or empty
    QString description;
    QString contentRating; // Everyone | Questionable | Mature
    QStringList tags;
    QVariantList properties; // normalised user properties (see projectinfo.cpp)
    QDateTime added;
    qint64 workshopId = 0;
    bool valid = false;
    bool supported = false;
    // Mural: the wallpaper's own size (scene canvas, video frame); 0 = fits any screen or unknown
    int width = 0;
    int height = 0;
    QString presetOf;     // a preset: the workshop id of the wallpaper it is for
    QString note;         // a line for the library about how this wallpaper plays (or why it can't)
    bool builtIn = false; // one of Wallpaper Engine's own example wallpapers (defaultprojects)

    QVariantMap toMap() const;
};

namespace Projects {
ProjectInfo read(const QString &pathOrFolder);
QString idFor(const QString &path);
bool isMediaFile(const QString &path);
void readResolution(ProjectInfo &info); // fills width/height (reads a little of the files)
QString typeForMedia(const QString &path);
}
