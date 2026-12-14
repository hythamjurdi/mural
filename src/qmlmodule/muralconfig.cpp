#include "muralconfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTimer>

MuralConfig *MuralConfig::instance()
{
    // Process-wide: Plasma may run several QML engines (one per screen); all share this object.
    static MuralConfig *s = new MuralConfig(QCoreApplication::instance());
    return s;
}

MuralConfig *MuralConfig::create(QQmlEngine *, QJSEngine *)
{
    auto *c = instance();
    QJSEngine::setObjectOwnership(c, QJSEngine::CppOwnership);
    return c;
}

MuralConfig::MuralConfig(QObject *parent)
    : QObject(parent)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/mural";
    QDir().mkpath(dir);
    m_settings = new QSettings(dir + "/mural.conf", QSettings::IniFormat, this);
    if (!QFileInfo::exists(m_settings->fileName())) {
        m_settings->setValue(QStringLiteral("General/Version"), QStringLiteral(MURAL_VERSION));
        m_settings->sync();
    }
    m_watcher.addPath(m_settings->fileName());
    // Another process (the app, or another plasmashell engine) changed the file: reload.
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        QTimer::singleShot(150, this, [this, path] {
            if (!m_watcher.files().contains(path) && QFileInfo::exists(path))
                m_watcher.addPath(path); // QSettings writes by replacing the file
            if (m_writing) {
                m_writing = false;
                return;
            }
            reload();
        });
    });
}

void MuralConfig::sync()
{
    m_writing = true;
    m_settings->sync();
    const QString f = m_settings->fileName();
    if (!m_watcher.files().contains(f))
        m_watcher.addPath(f);
}

void MuralConfig::reload()
{
    m_settings->sync();
    Q_EMIT changed();
}

void MuralConfig::toggleFavorite(const QString &id)
{
    QStringList f = favorites();
    if (f.contains(id))
        f.removeAll(id);
    else
        f << id;
    setFavorites(f);
}

void MuralConfig::markBroken(const QString &id)
{
    QStringList b = brokenWallpapers();
    if (!b.contains(id)) {
        b << id;
        setBrokenWallpapers(b);
    }
}

void MuralConfig::clearBroken(const QString &id)
{
    if (id.isEmpty()) {
        setBrokenWallpapers({});
        return;
    }
    QStringList b = brokenWallpapers();
    b.removeAll(id);
    setBrokenWallpapers(b);
}

QString MuralConfig::displayName(const QString &screen) const
{
    const QString n = screenNicknames().value(screen).toString().trimmed();
    return n.isEmpty() ? screen : n;
}

void MuralConfig::setNickname(const QString &screen, const QString &nickname)
{
    QVariantMap m = screenNicknames();
    if (nickname.trimmed().isEmpty())
        m.remove(screen);
    else
        m[screen] = nickname.trimmed();
    setScreenNicknames(m);
}
