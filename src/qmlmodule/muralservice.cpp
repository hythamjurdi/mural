#include "muralservice.h"
#include "drmglobal.h"
#include "memoryprobe.h"
#include "muralconfig.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaMethod>
#include <QMetaProperty>

MuralService *MuralService::instance()
{
    static MuralService *s = new MuralService(QCoreApplication::instance());
    return s;
}

MuralService::MuralService(QObject *parent)
    : QObject(parent)
{
    m_changeDebounce.setSingleShot(true);
    m_changeDebounce.setInterval(200);
    connect(&m_changeDebounce, &QTimer::timeout, this, &MuralService::StatusChanged);
    m_monitorTimeout.setSingleShot(true);
    m_monitorTimeout.setInterval(6000);
    connect(&m_monitorTimeout, &QTimer::timeout, this, [this] { SetMonitoring(false); });
}

void MuralService::ensureRegistered()
{
    if (m_registered)
        return;
    m_registered = true;
    auto bus = QDBusConnection::sessionBus();
    bus.registerObject(QStringLiteral("/Mural"), this, QDBusConnection::ExportScriptableContents);
    bus.registerService(QStringLiteral("io.github.hythamjurdi.Mural"));
}

void MuralService::add(ScreenController *c)
{
    ensureRegistered();
    m_screens << c;
    connect(c, &ScreenController::changed, &m_changeDebounce, qOverload<>(&QTimer::start));
    m_changeDebounce.start();
}

void MuralService::remove(ScreenController *c)
{
    m_screens.removeAll(c);
    m_screens.removeAll(nullptr);
    m_changeDebounce.start();
}

QList<ScreenController *> MuralService::screens() const
{
    QList<ScreenController *> out;
    for (const auto &p : m_screens)
        if (p)
            out << p;
    std::sort(out.begin(), out.end(), [](ScreenController *a, ScreenController *b) {
        return a->property("screenName").toString() < b->property("screenName").toString();
    });
    return out;
}

template<typename F>
void MuralService::forScreens(int screen, F f)
{
    const auto list = screens();
    for (int i = 0; i < list.size(); ++i)
        if (screen < 0 || screen == i)
            f(list[i]);
}

QString MuralService::Status()
{
    QJsonArray arr;
    const auto list = screens();
    for (int i = 0; i < list.size(); ++i) {
        QJsonObject o = QJsonObject::fromVariantMap(list[i]->toMap());
        o["index"] = i;
        arr << o;
    }
    QJsonObject root;
    root["screens"] = arr;
    root["host"] = QJsonObject::fromVariantMap(MemoryProbe::toMap(MemoryProbe::measureSelf()));
    root["gpuDevice"] = QJsonObject::fromVariantMap(MemoryProbe::gpuDevice());
    root["version"] = QStringLiteral(MURAL_VERSION);
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

QString MuralService::Diagnostics()
{
    QJsonArray arr;
    const auto list = screens();
    for (int i = 0; i < list.size(); ++i) {
        QJsonObject o = QJsonObject::fromVariantMap(list[i]->diagnostics());
        o["index"] = i;
        arr << o;
    }
    QJsonObject root;
    root["screens"] = arr;
    root["gpu"] = QJsonObject::fromVariantMap(DrmGlobal::info());
    root["host"] = QJsonObject::fromVariantMap(MemoryProbe::toMap(MemoryProbe::measureSelf()));
    const QString activeInteg = DrmGlobal::activeIntegration();
    root["bufferIntegration"] = activeInteg.isEmpty() ? MuralConfig::instance()->bufferIntegration()
                                                       : activeInteg + QStringLiteral(" (setting: ") + MuralConfig::instance()->bufferIntegration() + QLatin1Char(')');
    root["safeMode"] = MuralConfig::instance()->safeMode();
    root["broken"] = QJsonArray::fromStringList(MuralConfig::instance()->brokenWallpapers());
    root["version"] = QStringLiteral(MURAL_VERSION);
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

void MuralService::SetMonitoring(bool on)
{
    for (auto *c : screens())
        c->setMonitoring(on);
    if (on)
        m_monitorTimeout.start(); // the app re-arms this while its monitor is open
}

void MuralService::Pause(int s) { forScreens(s, [](auto *c) { Q_EMIT c->pauseRequested(); }); }
void MuralService::Resume(int s) { forScreens(s, [](auto *c) { Q_EMIT c->resumeRequested(); }); }
void MuralService::TogglePause(int s) { forScreens(s, [](auto *c) { Q_EMIT c->togglePauseRequested(); }); }
void MuralService::Stop(int s) { forScreens(s, [](auto *c) { Q_EMIT c->stopRequested(); }); }
void MuralService::Next(int s) { forScreens(s, [](auto *c) { Q_EMIT c->nextRequested(); }); }
void MuralService::Previous(int s) { forScreens(s, [](auto *c) { Q_EMIT c->previousRequested(); }); }
void MuralService::Random(int s) { forScreens(s, [](auto *c) { Q_EMIT c->randomRequested(); }); }
void MuralService::ToggleMute(int s) { forScreens(s, [](auto *c) { Q_EMIT c->toggleMuteRequested(); }); }
void MuralService::Reload(int s) { forScreens(s, [](auto *c) { Q_EMIT c->reloadRequested(); }); }
void MuralService::Identify(int s) { forScreens(s, [](auto *c) { Q_EMIT c->identifyRequested(); }); }
void MuralService::SetWallpaper(int s, const QString &path)
{
    forScreens(s, [&path](auto *c) { Q_EMIT c->setWallpaperRequested(path); });
}

// ---------------------------------------------------------------------------------------

ScreenController::ScreenController(QObject *parent)
    : QObject(parent)
{
    // Each property has its own NOTIFY (avoids QML binding loops); `changed` aggregates them for D-Bus.
    const QMetaObject *mo = metaObject();
    const QMetaMethod aggregate = mo->method(mo->indexOfSignal("changed()"));
    for (int i = mo->propertyOffset(); i < mo->propertyCount(); ++i) {
        const QMetaProperty p = mo->property(i);
        const QByteArray name(p.name());
        if (p.hasNotifySignal() && name != "monitoring" && name != "rendererLog" && name != "commandLine")
            connect(this, p.notifySignal(), this, aggregate);
    }
    MuralService::instance()->add(this);
}

ScreenController::~ScreenController()
{
    MuralService::instance()->remove(this);
}

void ScreenController::setMonitoring(bool m)
{
    if (m_monitoring == m)
        return;
    m_monitoring = m;
    Q_EMIT monitoringChanged();
}

QVariantMap ScreenController::hostMemory() const
{
    return MemoryProbe::toMap(MemoryProbe::measureSelf());
}

QVariantMap ScreenController::diagnostics() const
{
    QVariantMap m = toMap();
    m["commandLine"] = m_commandLine;
    m["log"] = m_rendererLog;
    return m;
}

QVariantMap ScreenController::toMap() const
{
    return {
        {"screen", m_screenName},
        {"nickname", MuralConfig::instance()->displayName(m_screenName)}, {"title", m_title}, {"path", m_path}, {"type", m_type},
        {"state", m_state}, {"reason", m_reason}, {"muted", m_muted}, {"audioEnabled", m_audioEnabled},
        {"memory", m_memory}, {"renderMode", m_renderMode}, {"lastError", m_lastError},
    };
}
