#pragma once
#include <QDBusServiceWatcher>
#include <QObject>
#include <QQmlEngine>
#include <QTimer>
#include <QVariantList>

// Client side of the D-Bus API, used by the Mural app (Monitor page, "Apply to screen").
class MuralRemote : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool available READ available NOTIFY statusChanged)
    Q_PROPERTY(QVariantList screens READ screens NOTIFY statusChanged)
    Q_PROPERTY(QVariantMap host READ host NOTIFY statusChanged)
    Q_PROPERTY(QVariantMap gpuDevice READ gpuDevice NOTIFY statusChanged)
    Q_PROPERTY(bool monitoring READ monitoring WRITE setMonitoring NOTIFY monitoringChanged)

public:
    explicit MuralRemote(QObject *parent = nullptr);
    bool available() const { return m_available; }
    QVariantList screens() const { return m_screens; }
    QVariantMap host() const { return m_host; }
    QVariantMap gpuDevice() const { return m_gpuDevice; }
    bool monitoring() const { return m_monitoring; }
    void setMonitoring(bool m);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void pause(int screen) { call("Pause", screen); }
    Q_INVOKABLE void resume(int screen) { call("Resume", screen); }
    Q_INVOKABLE void togglePause(int screen) { call("TogglePause", screen); }
    Q_INVOKABLE void stop(int screen) { call("Stop", screen); }
    Q_INVOKABLE void next(int screen) { call("Next", screen); }
    Q_INVOKABLE void previous(int screen) { call("Previous", screen); }
    Q_INVOKABLE void random(int screen) { call("Random", screen); }
    Q_INVOKABLE void toggleMute(int screen) { call("ToggleMute", screen); }
    Q_INVOKABLE void reload(int screen) { call("Reload", screen); }
    Q_INVOKABLE void identify(int screen) { call("Identify", screen); }
    Q_INVOKABLE void setWallpaper(int screen, const QString &path);

Q_SIGNALS:
    void statusChanged();
    void monitoringChanged();

private Q_SLOTS:
    void onRemoteChanged();

private:
    void call(const char *method, int screen);
    bool m_available = false, m_monitoring = false;
    QVariantList m_screens;
    QVariantMap m_host, m_gpuDevice;
    QTimer m_poll;
    QDBusServiceWatcher m_watcher;
};
