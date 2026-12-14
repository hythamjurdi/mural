#pragma once
#include <QObject>
#include <QProcess>
#include <QQmlEngine>
#include <QTimer>

// Session-wide state used by the playback rules: screen locked, idle time, system going to
// sleep, and whether *other* applications are playing audio (for auto-mute).
class SystemState : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool locked READ locked NOTIFY lockedChanged)
    Q_PROPERTY(int idleSeconds READ idleSeconds NOTIFY idleChanged)
    Q_PROPERTY(bool sleeping READ sleeping NOTIFY sleepingChanged)
    Q_PROPERTY(bool otherAudioPlaying READ otherAudioPlaying NOTIFY otherAudioChanged)
    Q_PROPERTY(bool onBattery READ onBattery NOTIFY onBatteryChanged)

public:
    static SystemState *instance();
    static SystemState *create(QQmlEngine *, QJSEngine *);

    bool locked() const { return m_locked; }
    int idleSeconds() const { return m_idleSeconds; }
    bool sleeping() const { return m_sleeping; }
    bool otherAudioPlaying() const { return m_otherAudio; }
    bool onBattery() const { return m_onBattery; }

    // Capture sources for audio-reactive wallpapers: [{name, description, monitor}]
    Q_INVOKABLE QVariantList audioSources() const;

    // Audio polling only runs while at least one screen needs it (audio enabled + auto-mute).
    Q_INVOKABLE void retainAudioWatch();
    Q_INVOKABLE void releaseAudioWatch();

Q_SIGNALS:
    void lockedChanged();
    void idleChanged();
    void sleepingChanged();
    void otherAudioChanged();
    void onBatteryChanged();

private Q_SLOTS:
    void onScreenSaverActive(bool active);
    void onPrepareForSleep(bool sleeping);
    void onUPowerChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    explicit SystemState(QObject *parent = nullptr);
    void pollIdle();
    void pollAudio();

    bool m_locked = false, m_sleeping = false, m_otherAudio = false, m_onBattery = false;
    void readBattery();
    int m_idleSeconds = 0;
    int m_audioWatchers = 0;
    QTimer m_idleTimer, m_audioTimer;
    QProcess *m_pactl = nullptr;
};
