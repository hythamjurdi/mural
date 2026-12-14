// Mural app: Workshop browser, library, live memory monitor and global settings.
// The wallpapers themselves run inside Plasma; this app is only open when you want it.

#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlNetworkAccessManagerFactory>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTimer>
#include <QtWebEngineQuick>
#include <QUrl>

class CachedNamFactory : public QQmlNetworkAccessManagerFactory
{
public:
    QNetworkAccessManager *create(QObject *parent) override
    {
        auto *nam = new QNetworkAccessManager(parent);
        auto *cache = new QNetworkDiskCache(nam);
        cache->setCacheDirectory(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/mural/http");
        cache->setMaximumCacheSize(256LL * 1024 * 1024); // preview thumbnails
        nam->setCache(cache);
        return nam;
    }
};

int main(int argc, char *argv[])
{
    QtWebEngineQuick::initialize(); // Steam sign-in / direct subscribe (browser starts only when used)
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("mural"));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("Mural"));
    QGuiApplication::setOrganizationName(QStringLiteral("mural"));
    QGuiApplication::setOrganizationDomain(QStringLiteral("mural"));
    QGuiApplication::setApplicationVersion(QStringLiteral(MURAL_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.hythamjurdi.mural"));
    QGuiApplication::setWindowIcon(QIcon::fromTheme(QStringLiteral("io.github.hythamjurdi.mural"),
                                                    QIcon::fromTheme(QStringLiteral("preferences-desktop-wallpaper"))));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Wallpaper Engine browser and controls for KDE Plasma"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({{"p", "page"}, "Page to open: browse, library, monitor, settings", "page", "browse"});
    parser.process(app);

    QQmlApplicationEngine engine;
    CachedNamFactory factory;
    engine.setNetworkAccessManagerFactory(&factory);
    const QString devQml = QCoreApplication::applicationDirPath() + "/../../qml";
    if (QDir(devQml).exists())
        engine.addImportPath(devQml); // running from the build tree
    engine.rootContext()->setContextProperty(QStringLiteral("startPage"), parser.value("page"));
    engine.load(QUrl(QStringLiteral("qrc:/mural-app/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;

    // Test hook: MURAL_TEST_GRAB=/path/shot.png[,ms] saves a screenshot and quits.
    const QString grab = qEnvironmentVariable("MURAL_TEST_GRAB");
    if (!grab.isEmpty()) {
        const QStringList parts = grab.split(',');
        QTimer::singleShot(parts.value(1, "4000").toInt(), &app, [&engine, parts] {
            if (auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
                w->grabWindow().save(parts.first());
            QCoreApplication::quit();
        });
    }
    return app.exec();
}
