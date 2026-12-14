#include "muralremote.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

static const QString kService = QStringLiteral("io.github.hythamjurdi.Mural");
static const QString kPath = QStringLiteral("/Mural");
static const QString kIface = QStringLiteral("io.github.hythamjurdi.Mural");

MuralRemote::MuralRemote(QObject *parent)
    : QObject(parent)
{
    m_poll.setInterval(3000);
    connect(&m_poll, &QTimer::timeout, this, &MuralRemote::refresh);
    m_poll.start();
    QDBusConnection::sessionBus().connect(kService, kPath, kIface, QStringLiteral("StatusChanged"), this, SLOT(onRemoteChanged()));
    m_watcher.setConnection(QDBusConnection::sessionBus());
    m_watcher.addWatchedService(kService);
    connect(&m_watcher, &QDBusServiceWatcher::serviceRegistered, this, &MuralRemote::refresh);
    connect(&m_watcher, &QDBusServiceWatcher::serviceUnregistered, this, &MuralRemote::refresh);
    refresh();
}

void MuralRemote::onRemoteChanged()
{
    refresh();
}

void MuralRemote::setMonitoring(bool m)
{
    if (m_monitoring == m)
        return;
    m_monitoring = m;
    m_poll.setInterval(m ? 1000 : 3000);
    Q_EMIT monitoringChanged();
    refresh();
}

void MuralRemote::refresh()
{
    auto bus = QDBusConnection::sessionBus();
    if (m_monitoring) {
        auto mon = QDBusMessage::createMethodCall(kService, kPath, kIface, QStringLiteral("SetMonitoring"));
        mon << true;
        bus.asyncCall(mon);
    }
    auto msg = QDBusMessage::createMethodCall(kService, kPath, kIface, QStringLiteral("Status"));
    auto *w = new QDBusPendingCallWatcher(bus.asyncCall(msg, 2000), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        QDBusPendingReply<QString> r = *w;
        w->deleteLater();
        if (!r.isValid()) {
            if (m_available || !m_screens.isEmpty()) {
                m_available = false;
                m_screens.clear();
                m_host.clear();
                Q_EMIT statusChanged();
            }
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(r.value().toUtf8()).object();
        m_available = true;
        m_screens = o.value("screens").toArray().toVariantList();
        m_host = o.value("host").toObject().toVariantMap();
        m_gpuDevice = o.value("gpuDevice").toObject().toVariantMap();
        Q_EMIT statusChanged();
    });
}

void MuralRemote::call(const char *method, int screen)
{
    auto msg = QDBusMessage::createMethodCall(kService, kPath, kIface, QString::fromLatin1(method));
    msg << screen;
    QDBusConnection::sessionBus().asyncCall(msg);
    QTimer::singleShot(400, this, &MuralRemote::refresh);
}

void MuralRemote::setWallpaper(int screen, const QString &path)
{
    auto msg = QDBusMessage::createMethodCall(kService, kPath, kIface, QStringLiteral("SetWallpaper"));
    msg << screen << path;
    QDBusConnection::sessionBus().asyncCall(msg);
    QTimer::singleShot(800, this, &MuralRemote::refresh);
}
