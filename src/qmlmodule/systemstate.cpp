#include "systemstate.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

SystemState *SystemState::instance()
{
    static SystemState *s = new SystemState(QCoreApplication::instance());
    return s;
}

SystemState *SystemState::create(QQmlEngine *, QJSEngine *)
{
    auto *s = instance();
    QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership);
    return s;
}

SystemState::SystemState(QObject *parent)
    : QObject(parent)
{
    auto session = QDBusConnection::sessionBus();
    session.connect(QString(), QStringLiteral("/org/freedesktop/ScreenSaver"), QStringLiteral("org.freedesktop.ScreenSaver"),
                    QStringLiteral("ActiveChanged"), this, SLOT(onScreenSaverActive(bool)));
    session.connect(QString(), QStringLiteral("/ScreenSaver"), QStringLiteral("org.freedesktop.ScreenSaver"),
                    QStringLiteral("ActiveChanged"), this, SLOT(onScreenSaverActive(bool)));
    QDBusConnection::systemBus().connect(QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
                                         QStringLiteral("org.freedesktop.login1.Manager"), QStringLiteral("PrepareForSleep"),
                                         this, SLOT(onPrepareForSleep(bool)));

    // Initial lock state
    auto msg = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("/ScreenSaver"),
                                              QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("GetActive"));
    auto *w = new QDBusPendingCallWatcher(session.asyncCall(msg), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        QDBusPendingReply<bool> r = *w;
        if (r.isValid())
            onScreenSaverActive(r.value());
        w->deleteLater();
    });

    // Laptop on battery (UPower)
    QDBusConnection::systemBus().connect(QStringLiteral("org.freedesktop.UPower"), QStringLiteral("/org/freedesktop/UPower"),
                                         QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("PropertiesChanged"),
                                         this, SLOT(onUPowerChanged(QString, QVariantMap, QStringList)));
    readBattery();

    m_idleTimer.setInterval(15000);
    connect(&m_idleTimer, &QTimer::timeout, this, &SystemState::pollIdle);
    m_idleTimer.start();

    m_audioTimer.setInterval(3000);
    connect(&m_audioTimer, &QTimer::timeout, this, &SystemState::pollAudio);
}

void SystemState::onScreenSaverActive(bool active)
{
    if (m_locked == active)
        return;
    m_locked = active;
    Q_EMIT lockedChanged();
}

void SystemState::onPrepareForSleep(bool sleeping)
{
    if (m_sleeping == sleeping)
        return;
    m_sleeping = sleeping;
    Q_EMIT sleepingChanged();
}

void SystemState::pollIdle()
{
    auto msg = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("/ScreenSaver"),
                                              QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("GetSessionIdleTime"));
    auto *w = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(msg), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        QDBusPendingReply<uint> r = *w;
        if (r.isValid()) {
            // KDE returns milliseconds (KIdleTime)
            const int secs = int(r.value() / 1000);
            if (secs != m_idleSeconds) {
                m_idleSeconds = secs;
                Q_EMIT idleChanged();
            }
            // poll faster while idle so we react quickly when the user comes back
            m_idleTimer.setInterval(secs > 30 ? 3000 : 15000);
        }
        w->deleteLater();
    });
}

void SystemState::retainAudioWatch()
{
    if (m_audioWatchers++ == 0) {
        m_audioTimer.start();
        pollAudio();
    }
}

void SystemState::releaseAudioWatch()
{
    if (m_audioWatchers > 0 && --m_audioWatchers == 0) {
        m_audioTimer.stop();
        if (m_otherAudio) {
            m_otherAudio = false;
            Q_EMIT otherAudioChanged();
        }
    }
}

void SystemState::pollAudio()
{
    if (m_pactl)
        return;
    const QString pactl = QStandardPaths::findExecutable(QStringLiteral("pactl"));
    if (pactl.isEmpty())
        return;
    m_pactl = new QProcess(this);
    connect(m_pactl, &QProcess::finished, this, [this] {
        const QJsonDocument doc = QJsonDocument::fromJson(m_pactl->readAllStandardOutput());
        bool playing = false;
        for (const auto &v : doc.array()) {
            const QJsonObject o = v.toObject();
            if (o.value("corked").toBool())
                continue;
            const QJsonObject props = o.value("properties").toObject();
            const QString name = props.value("application.name").toString().toLower();
            const QString id = props.value("application.id").toString().toLower();
            const QString bin = props.value("application.process.binary").toString().toLower();
            if (name.contains("mural") || id == "mural" || bin.contains("mural") || bin.contains("linux-wallpaperengine")
                || name.contains("linux-wallpaperengine"))
                continue;
            playing = true;
            break;
        }
        if (playing != m_otherAudio) {
            m_otherAudio = playing;
            Q_EMIT otherAudioChanged();
        }
        m_pactl->deleteLater();
        m_pactl = nullptr;
    });
    m_pactl->start(pactl, {"-f", "json", "list", "sink-inputs"});
}

void SystemState::readBattery()
{
    auto msg = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.UPower"), QStringLiteral("/org/freedesktop/UPower"),
                                              QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    msg << QStringLiteral("org.freedesktop.UPower") << QStringLiteral("OnBattery");
    auto *w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        QDBusPendingReply<QDBusVariant> r = *w;
        if (r.isValid()) {
            const bool on = r.value().variant().toBool();
            if (on != m_onBattery) {
                m_onBattery = on;
                Q_EMIT onBatteryChanged();
            }
        }
        w->deleteLater();
    });
}

void SystemState::onUPowerChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated)
{
    if (interface != QLatin1String("org.freedesktop.UPower"))
        return;
    if (changed.contains(QStringLiteral("OnBattery"))) {
        const bool on = changed.value(QStringLiteral("OnBattery")).toBool();
        if (on != m_onBattery) {
            m_onBattery = on;
            Q_EMIT onBatteryChanged();
        }
    } else if (invalidated.contains(QStringLiteral("OnBattery"))) {
        readBattery();
    }
}

QVariantList SystemState::audioSources() const
{
    QVariantList out;
    const QString pactl = QStandardPaths::findExecutable(QStringLiteral("pactl"));
    if (pactl.isEmpty())
        return out;
    QProcess p;
    p.start(pactl, {QStringLiteral("--format=json"), QStringLiteral("list"), QStringLiteral("sources")});
    if (!p.waitForFinished(2000))
        return out;
    const auto doc = QJsonDocument::fromJson(p.readAllStandardOutput());
    for (const auto &v : doc.array()) {
        const auto o = v.toObject();
        const QString name = o.value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            continue;
        QString desc = o.value(QStringLiteral("description")).toString();
        if (desc.isEmpty())
            desc = name;
        const QString of = o.value(QStringLiteral("monitor_of_sink")).toString();
        const bool monitor = (!of.isEmpty() && of != QLatin1String("n/a")) || name.endsWith(QLatin1String(".monitor"));
        out.append(QVariantMap{{QStringLiteral("name"), name}, {QStringLiteral("description"), desc}, {QStringLiteral("monitor"), monitor}});
    }
    return out;
}
