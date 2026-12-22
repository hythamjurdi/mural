// SPDX-License-Identifier: GPL-2.0-or-later
// mural-scene: runs ONE scene wallpaper with Mural's scene renderer (third_party/scene-renderer)
// in its own process, as a Wayland client of Mural's private compositor. Its crashes can't touch
// plasmashell. Control: JSON lines on stdin ({"cmd":"pause"|"resume"|"audio", ...}). EOF = quit.

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QImage>
#include "sandbox.h"
#include <QQmlContext>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <cmath>
#include <QTemporaryDir>
#include "videoscene.h"
#include <QUrl>
#include <QTimer>

#include <cstdio>
#include <memory>

#include <QDir>
#include <QStandardPaths>
#include <QtQml/qqml.h>

#include "SceneBackend.hpp"
#include "mediawatcher.h"
#include "MediaArt.hpp"
#include "WPSceneScriptHost.hpp"

#include <unistd.h>
#include <malloc.h>

namespace wallpaper::vulkan
{
void SetSpan(double x, double y, double w, double h, double cw, double ch);
void SetAlign(double x, double y);
}

class Controller : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QUrl source MEMBER source CONSTANT)
    Q_PROPERTY(QUrl assets MEMBER assets CONSTANT)
    Q_PROPERTY(int fps MEMBER fps CONSTANT)
    Q_PROPERTY(int fill MEMBER fill CONSTANT)
    Q_PROPERTY(double speed MEMBER speed CONSTANT)
    Q_PROPERTY(int width MEMBER width CONSTANT)
    Q_PROPERTY(int height MEMBER height CONSTANT)
    Q_PROPERTY(bool muted MEMBER muted NOTIFY audioChanged)
    Q_PROPERTY(int volume MEMBER volume NOTIFY audioChanged)
    Q_PROPERTY(bool paused MEMBER paused NOTIFY pausedChanged)
    Q_PROPERTY(QString userProps MEMBER userProps NOTIFY propsChanged)
    Q_PROPERTY(double renderScale MEMBER renderScale CONSTANT)
    Q_PROPERTY(bool mouse MEMBER mouse CONSTANT)
public:
    QString userProps;
    QUrl source, assets;
    int fps = 30, fill = 2, width = 1920, height = 1080, volume = 50;
    double speed = 1.0;
    bool muted = true, paused = false, mouse = false;
    double renderScale = 1.0;

    void handle(const QJsonObject &msg)
    {
        const QString cmd = msg.value("cmd").toString();
        if (cmd == QLatin1String("pause") || cmd == QLatin1String("resume")) {
            paused = cmd == QLatin1String("pause");
            Q_EMIT pausedChanged();
        } else if (cmd == QLatin1String("props")) {
            userProps = QString::fromUtf8(QJsonDocument(msg.value("props").toObject()).toJson(QJsonDocument::Compact));
            Q_EMIT propsChanged();
        } else if (cmd == QLatin1String("pointer") && mouse) {
            Q_EMIT pointer(msg.value("x").toDouble(0.5), msg.value("y").toDouble(0.5));
        } else if (cmd == QLatin1String("click") && mouse) {
            Q_EMIT click(msg.value("x").toDouble(0.5), msg.value("y").toDouble(0.5));
        } else if (cmd == QLatin1String("audio")) {
            muted = msg.value("muted").toBool(muted);
            volume = msg.value("volume").toInt(volume);
            Q_EMIT audioChanged();
        }
    }
    // Tells Mural the scene has drawn (loading a big 3D scene can take a while)
    Q_INVOKABLE void reportFirstFrame()
    {
        fputs("MURAL_READY\n", stdout);
        fflush(stdout);
    }
Q_SIGNALS:
    void audioChanged();
    void pausedChanged();
    void propsChanged();
    void pointer(double x, double y);
    void click(double x, double y);
};

int main(int argc, char *argv[])
{
    // Keep memory low: buffers of 1 MiB and more (video packets, decoded frames, image data)
    // go straight back to the system when freed instead of staying in glibc's pools, and at
    // most two pools serve all threads. A 128 Mbit/s video kept ~80 MB of freed buffers before.
    mallopt(M_MMAP_THRESHOLD, 1 << 20);
    mallopt(M_ARENA_MAX, 2);

    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "wayland");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL); // the scene item needs OpenGL
    QGuiApplication app(argc, argv);
    // and hand freed memory back every 15 s
    QTimer trimTimer;
    QObject::connect(&trimTimer, &QTimer::timeout, [] { malloc_trim(0); });
    trimTimer.start(15000);
    QGuiApplication::setApplicationName(QStringLiteral("mural-scene"));
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.hythamjurdi.mural")); // so the desktop portal knows the app

    QCommandLineParser p;
    p.addOptions({
        {"source", "Scene file (scene.json / scene.pkg)", "path"},
        {"assets", "Wallpaper Engine assets folder", "path"},
        {"width", "Width", "px", "1920"},
        {"height", "Height", "px", "1080"},
        {"fps", "Frame rate cap", "fps", "30"},
        {"fill", "0 stretch, 1 fit, 2 crop", "mode", "2"},
        {"speed", "Playback speed", "x", "1"},
        {"volume", "Volume 0-100", "v", "50"},
        {"muted", "Start muted"},
        {"props", "User properties (JSON object)", "json"},
        {"no-media", "Don't tell scene scripts what the desktop's media players are playing"},
        {"render-scale", "Render at this fraction of the window size (0.25-1)", "scale", "1"},
        {"mouse", "Accept the mouse position and clicks on stdin (parallax, hover, clicks)"},
        {"span", "Show this part of a wallpaper spanning several screens", "x,y,w,h,canvasW,canvasH"},
        {"align", "Where a cropped wallpaper is anchored: x,y from 0 (left/top) to 1 (right/bottom)", "x,y", "0.5,0.5"},
        {"video", "Play this video file as the wallpaper (instead of --source); --fps 0 = the video's own rate", "file"},
        {"prepare-only", "With --video: write the video scene, print its folder and exit (for tests)"},
        {"low-vram", "Video memory saving mode: layer effects at the size shown, pictures no larger than the screen needs"},
        {"no-lockdown", "Don't lock this process down (Landlock): it may then read any of your files"},
    });
    p.addHelpOption();
    p.process(app);

    Controller ctl;
    QString source = p.value("source"), assets = p.value("assets");
    // Video wallpaper: a one-layer scene around the file, in a folder removed on exit.
    std::unique_ptr<QTemporaryDir> videoDir;
    int videoFps = 0;
    if (p.isSet("video")) {
        const QString file = p.value("video");
        const VideoInfo info = probeVideo(file);
        if (!info.error.isEmpty()) {
            fprintf(stderr, "mural-scene: %s\n", qPrintable(info.error));
            return 2;
        }
        QString base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (base.isEmpty())
            base = QDir::tempPath();
        QDir().mkpath(base + QStringLiteral("/mural"));
        videoDir = std::make_unique<QTemporaryDir>(base + QStringLiteral("/mural/video-XXXXXX"));
        if (!videoDir->isValid()) {
            fprintf(stderr, "mural-scene: cannot create a folder for the video scene\n");
            return 2;
        }
        if (const QString err = writeVideoScene(videoDir->path(), file, info); !err.isEmpty()) {
            fprintf(stderr, "mural-scene: %s\n", qPrintable(err));
            return 2;
        }
        source = videoDir->path() + QStringLiteral("/scene.json");
        // Decode on the renderer's own Vulkan device (one device, frames stay on the GPU).
        // MURAL_VIDEO_SEPARATE_DEVICE=1 keeps the 0.7 behaviour (FFmpeg's own device).
        if (qEnvironmentVariableIsEmpty("MURAL_VIDEO_SEPARATE_DEVICE"))
            qputenv("MURAL_VIDEO_DECODE", "1");
        // a video that cannot play ends the process, so Mural can fall back
        qputenv("MURAL_VIDEO_EXIT_ON_FAIL", "1");
        videoFps = info.fps > 0 ? qBound(1, int(std::lround(info.fps)), 60) : 30;
        fprintf(stderr, "mural-scene: video %dx%d %.2f fps %s %s range\n", info.width, info.height, info.fps,
                info.bt709 ? "BT.709" : "BT.601", info.fullRange ? "full" : "limited");
        if (p.isSet("prepare-only")) {
            videoDir->setAutoRemove(false);
            printf("%s\n", qPrintable(videoDir->path()));
            return 0;
        }
    }
    // 0.3.1 kept corrected scene copies here; the renderer fixes those scenes itself now.
    QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/mural/scene-compat")).removeRecursively();
    ctl.source = QUrl::fromLocalFile(source);
    ctl.assets = QUrl::fromLocalFile(assets);
    ctl.width = p.value("width").toInt();
    ctl.height = p.value("height").toInt();
    ctl.fps = p.value("fps").toInt();
    if (videoDir && ctl.fps <= 0)
        ctl.fps = videoFps; // the video's own frame rate (60 at most)
    ctl.fill = p.value("fill").toInt();
    ctl.speed = p.value("speed").toDouble();
    ctl.volume = p.value("volume").toInt();
    ctl.muted = p.isSet("muted");
    ctl.userProps = p.value("props");
    ctl.renderScale = qBound(0.25, p.value("render-scale").toDouble(), 1.0);
    if (!(ctl.renderScale > 0))
        ctl.renderScale = 1.0;
    ctl.mouse = p.isSet("mouse");
    // Video memory saving mode: the renderer shrinks layer effect buffers to the size shown,
    // and pictures load no larger than the screen needs (the next power of two up, so a
    // picture filling the screen keeps full sharpness).
    if (p.isSet("low-vram")) {
        qputenv("MURAL_LOW_VRAM", "1");
        if (qEnvironmentVariableIsEmpty("MURAL_TEXTURE_LIMIT") && !p.isSet("span")) {
            int limit = 1024;
            while (limit < qMax(ctl.width, ctl.height))
                limit *= 2;
            qputenv("MURAL_TEXTURE_LIMIT", QByteArray::number(limit));
        }
        fprintf(stderr, "mural-scene: video memory saving mode (pictures up to %s px)\n",
                qgetenv("MURAL_TEXTURE_LIMIT").isEmpty() ? "full size" : qgetenv("MURAL_TEXTURE_LIMIT").constData());
    }
    if (p.isSet("span")) {
        const QStringList v = p.value("span").split(QLatin1Char(','));
        if (v.size() == 6)
            wallpaper::vulkan::SetSpan(v[0].toDouble(), v[1].toDouble(), v[2].toDouble(), v[3].toDouble(),
                                       v[4].toDouble(), v[5].toDouble());
    }
    if (p.isSet("align") && !p.isSet("span")) {
        const QStringList v = p.value("align").split(QLatin1Char(','));
        if (v.size() == 2)
            wallpaper::vulkan::SetAlign(v[0].toDouble(), v[1].toDouble());
    }
    wallpaper::WPSceneScriptHost::SetMouseEnabled(ctl.mouse);

    QSocketNotifier stdinNotifier(STDIN_FILENO, QSocketNotifier::Read);
    QByteArray pending;
    QObject::connect(&stdinNotifier, &QSocketNotifier::activated, &app, [&] {
        char buf[4096];
        const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
        if (n <= 0) {
            app.quit();
            return;
        }
        pending.append(buf, int(n));
        int nl;
        while ((nl = pending.indexOf('\n')) >= 0) {
            const QJsonDocument doc = QJsonDocument::fromJson(pending.left(nl));
            pending.remove(0, nl + 1);
            if (doc.isObject())
                ctl.handle(doc.object());
        }
    });

    qmlRegisterType<scenebackend::SceneObject>("MuralScene", 1, 0, "SceneViewer");

    // Song title / artist / play state for scenes using Wallpaper Engine's media integration
    std::unique_ptr<MediaWatcher> media;
    if (!p.isSet("no-media")) {
        media = std::make_unique<MediaWatcher>(wallpaper::media_art::kSize);
        QObject::connect(media.get(), &MediaWatcher::mediaChanged, [](const QString &json) {
            wallpaper::WPSceneScriptHost::SetMedia(json.toStdString());
        });
        QObject::connect(media.get(), &MediaWatcher::artChanged, [](const QImage &art) {
            wallpaper::media_art::Set(art.isNull() ? nullptr : reinterpret_cast<const std::uint8_t *>(art.constBits()));
        });
    }

    // Lock the process down before any wallpaper file is parsed: read only the system, the
    // wallpaper's folders and desktop settings; write only caches; no TCP.
    if (!p.isSet("no-lockdown") && qEnvironmentVariableIntValue("MURAL_NO_LOCKDOWN") != 1) {
        QStringList reads;
        if (!source.isEmpty()) {
            const QFileInfo src(source);
            reads << src.absolutePath() << QFileInfo(src.absolutePath()).absolutePath(); // + other workshop items
        }
        if (!assets.isEmpty())
            reads << assets;
        if (p.isSet("video")) {
            const QFileInfo v(p.value("video"));
            reads << v.absoluteFilePath() << v.canonicalFilePath();
        }
        // album art: players hand out web addresses (Spotify, browsers) or pictures in these places
        const bool mediaArt = !p.isSet("no-media");
        if (mediaArt)
            reads << QDir::homePath() + QStringLiteral("/.mozilla/firefox/firefox-mpris")
                  << QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        const int abi = ApplyRendererSandbox(reads, mediaArt);
        if (const QByteArray t = qgetenv("MURAL_LOCKDOWN_SELFTEST"); !t.isEmpty()) { // tests: a file that must be out of reach
            QFile f(QString::fromLocal8Bit(t));
            fprintf(stderr, "mural-scene: lockdown self-test: %s %s\n", t.constData(), f.open(QIODevice::ReadOnly) ? "READABLE" : "blocked");
        }
        if (abi > 0)
            fprintf(stderr, "mural-scene: lockdown on (Landlock %d): personal files are out of reach%s\n", abi,
                    mediaArt ? "; web connections only for album art" : ", and the internet");
        else
            fprintf(stderr, "mural-scene: lockdown %s\n", abi == 0 ? "unavailable (this kernel has no Landlock)" : "could not be applied");
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("ctl"), &ctl);
    engine.load(QUrl(QStringLiteral("qrc:/mural-scene/main.qml")));
    if (engine.rootObjects().isEmpty())
        return 2;
    return app.exec();
}

#include "main.moc"
