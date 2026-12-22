#pragma once
#include "memoryprobe.h"
#include "projectinfo.h"

#include <QElapsedTimer>
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
#include <QQmlEngine>
#include <QSize>
#include <QTimer>
#include <QVariantMap>

// Runs ONE wallpaper in its own process (mpv / linux-wallpaperengine / mural-web) connected to
// this screen's private Wayland socket. A crash here can never take plasmashell down.
class Renderer : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    // inputs
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QString waylandSocket MEMBER m_socket NOTIFY settingsChanged)
    Q_PROPERTY(QSize size READ size WRITE setSize NOTIFY settingsChanged)
    Q_PROPERTY(int fps MEMBER m_fps NOTIFY settingsChanged)
    Q_PROPERTY(bool audioEnabled MEMBER m_audioEnabled NOTIFY settingsChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool autoMuteByEngine MEMBER m_engineAutoMute NOTIFY settingsChanged)
    Q_PROPERTY(double speed READ speed WRITE setSpeed NOTIFY speedChanged)
    Q_PROPERTY(int scaling READ scaling WRITE setScaling NOTIFY settingsChanged)  // 0 fill, 1 fit, 2 stretch
    Q_PROPERTY(int anchor READ anchor WRITE setAnchor NOTIFY settingsChanged)     // when filling: 0 centre, 1 top, 2 bottom, 3 left, 4 right
    Q_PROPERTY(QString hwdec MEMBER m_hwdec NOTIFY settingsChanged)
    Q_PROPERTY(int videoOutput MEMBER m_videoOutput NOTIFY settingsChanged)  // 0 auto, 1 opengl, 2 vulkan, 3 software
    Q_PROPERTY(int webMemoryMode MEMBER m_webMemoryMode NOTIFY settingsChanged) // 0 normal, 1 lean, 2 minimal
    Q_PROPERTY(bool softwareRendering MEMBER m_software NOTIFY settingsChanged)
    Q_PROPERTY(bool sceneDisableParticles MEMBER m_noParticles NOTIFY settingsChanged)
    Q_PROPERTY(bool sceneDisableParallax MEMBER m_noParallax NOTIFY settingsChanged)
    Q_PROPERTY(bool audioReactive MEMBER m_audioReactive NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap userProperties READ userProperties WRITE setUserProperties NOTIFY userPropertiesChanged)
    Q_PROPERTY(int memoryLimitMb MEMBER m_memoryLimitMb NOTIFY settingsChanged)
    Q_PROPERTY(bool monitorMemory READ monitorMemory WRITE setMonitorMemory NOTIFY monitorMemoryChanged)
    Q_PROPERTY(bool autoFallback MEMBER m_autoFallback NOTIFY settingsChanged)
    Q_PROPERTY(int cpuLimitPercent MEMBER m_cpuLimit NOTIFY settingsChanged)   // 0 = off
    Q_PROPERTY(double sceneRenderScale READ sceneRenderScale WRITE setSceneRenderScale NOTIFY settingsChanged)
    Q_PROPERTY(int sceneTextureLimit READ sceneTextureLimit WRITE setSceneTextureLimit NOTIFY settingsChanged) // px, 0 = none
    Q_PROPERTY(bool sceneShadows READ sceneShadows WRITE setSceneShadows NOTIFY settingsChanged)
    // 0 automatic (saving mode on graphics cards with 8 GB or less), 1 normal, 2 saving mode
    Q_PROPERTY(int vramMode READ vramMode WRITE setVramMode NOTIFY settingsChanged)
    Q_PROPERTY(bool lowVramActive READ lowVramActive NOTIFY settingsChanged)
    // 0: Mural's own video player (lighter; used when the video's sound is off), 1: mpv
    Q_PROPERTY(int videoEngine READ videoEngine WRITE setVideoEngine NOTIFY settingsChanged)
    Q_PROPERTY(bool sceneMouse READ sceneMouse WRITE setSceneMouse NOTIFY settingsChanged)
    // x, y, w, h of this screen inside the canvas of all screens, then canvas w, h (logical
    // pixels); empty = not spanned
    Q_PROPERTY(QVariantList span READ span WRITE setSpan NOTIFY settingsChanged)
    Q_PROPERTY(QString audioDevice READ audioDevice WRITE setAudioDevice NOTIFY settingsChanged) // capture source for audio-reactive wallpapers ("" = default output)
    Q_PROPERTY(int sceneEngine MEMBER m_sceneEngine NOTIFY settingsChanged)     // 0 auto, 1 linux-wallpaperengine, 2 Mural's scene renderer
    Q_PROPERTY(QString engine READ engine NOTIFY stateChanged)                  // what is actually running

    // outputs
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString type READ type NOTIFY projectChanged)
    Q_PROPERTY(QString title READ title NOTIFY projectChanged)
    Q_PROPERTY(QString wallpaperId READ wallpaperId NOTIFY projectChanged)
    Q_PROPERTY(qint64 pid READ pid NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap memory READ memory NOTIFY memoryChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY logChanged)
    Q_PROPERTY(QString log READ log NOTIFY logChanged)
    Q_PROPERTY(QString commandLine READ commandLine NOTIFY stateChanged)
    Q_PROPERTY(int restarts READ restarts NOTIFY stateChanged)
    Q_PROPERTY(QString fallbackNote READ fallbackNote NOTIFY stateChanged)
    // false while a scene is still loading (its window exists but nothing is drawn yet)
    Q_PROPERTY(bool contentReady READ contentReady NOTIFY contentReadyChanged)

public:
    enum State { Idle, Starting, Running, Paused, Stopped, Crashed, Broken, Unsupported, Missing };
    Q_ENUM(State)

    explicit Renderer(QObject *parent = nullptr);
    ~Renderer() override;

    QSize size() const { return m_size; }
    void setSize(const QSize &s);
    QString source() const { return m_source; }
    void setSource(const QString &s);
    bool muted() const { return m_muted; }
    void setMuted(bool m);
    int volume() const { return m_volume; }
    void setVolume(int v);
    double speed() const { return m_speed; }
    void setSpeed(double s);
    QVariantMap userProperties() const { return m_userProps; }
    void setUserProperties(const QVariantMap &p);
    bool monitorMemory() const { return m_monitorMemory; }
    void setMonitorMemory(bool m);

    State state() const { return m_state; }
    QString type() const { return m_project.type; }
    QString title() const { return m_project.title; }
    QString wallpaperId() const { return m_project.id; }
    qint64 pid() const { return m_process ? m_process->processId() : 0; }
    QVariantMap memory() const { return m_memory; }
    QString lastError() const { return m_lastError; }
    QString log() const { return m_log.join('\n'); }
    QString commandLine() const { return m_cmdline; }
    int restarts() const { return m_restarts; }
    QString fallbackNote() const { return m_fallbackNote; }
    QString engine() const { return m_engine; }
    bool contentReady() const { return m_contentReady; }
    static bool kdeSceneRendererAvailable();

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void restart();
    Q_INVOKABLE void refreshMemory();
    // Mouse over empty desktop, in 0..1 of this screen (scenes, when sceneMouse is on)
    Q_INVOKABLE void pointer(double x, double y);
    Q_INVOKABLE void click(double x, double y);
    // Mural: button down / up, for web wallpapers (long presses, drags)
    Q_INVOKABLE void press(double x, double y);
    Q_INVOKABLE void release(double x, double y);
    double sceneRenderScale() const { return m_sceneRenderScale; }
    int scaling() const { return m_scaling; }
    void setScaling(int v);
    int anchor() const { return m_anchor; }
    void setAnchor(int v);
    QString alignArg() const;
    void setSceneRenderScale(double v);
    int sceneTextureLimit() const { return m_sceneTextureLimit; }
    void setSceneTextureLimit(int v);
    bool sceneShadows() const { return m_sceneShadows; }
    int vramMode() const { return m_vramMode; }
    void setVramMode(int v);
    bool lowVramActive() const;
    // Total video memory of the graphics card (bytes), 0 when unknown
    static double cardVram();
    int videoEngine() const { return m_videoEngine; }
    void setVideoEngine(int v);
    void setSceneShadows(bool v);
    bool sceneMouse() const { return m_sceneMouse; }
    QString audioDevice() const { return m_audioDevice; }
    void setAudioDevice(const QString &v);
    QVariantList span() const { return m_span; }
    void setSpan(const QVariantList &v);
    void setSceneMouse(bool v);

Q_SIGNALS:
    void sourceChanged();
    void settingsChanged();
    void mutedChanged();
    void volumeChanged();
    void speedChanged();
    void userPropertiesChanged();
    void monitorMemoryChanged();
    void stateChanged();
    void projectChanged();
    void memoryChanged();
    void logChanged();
    void crashed(const QString &reason);
    void contentReadyChanged();
    void broken(const QString &reason);

private:
    void setState(State s);
    void launch();
    bool buildCommand(QString &program, QStringList &args, QProcessEnvironment &env);
    void onFinished(int code, QProcess::ExitStatus status);
    void appendLog(const QByteArray &data);
    void signalGroup(int sig);
    void sendWeb(const QVariantMap &msg);
    void sendMpv(const QVariantList &command);
    void connectMpv();
    void applyLiveAudio();
    void updateMemoryTimer();
    bool tryFallback();

    QString m_source, m_socket;
    QSize m_size{1920, 1080};
    QSize m_launchSize;
    QTimer m_resizeTimer;
    int m_fps = 30;
    bool m_audioEnabled = false, m_muted = false, m_engineAutoMute = true;
    int m_volume = 50;
    double m_speed = 1.0;
    int m_scaling = 0;
    int m_anchor = 0;
    QString m_hwdec = QStringLiteral("auto-safe");
    int m_videoOutput = 0, m_webMemoryMode = 1;
    bool m_software = false, m_noParticles = false, m_noParallax = false, m_audioReactive = true;
    QVariantMap m_userProps;
    int m_memoryLimitMb = 0;
    bool m_monitorMemory = false;
    bool m_autoFallback = true;

    // fallback state for this source (reset when the source changes)
    int m_effVideoOutput = -1, m_effWebMode = -1;
    bool m_effSoftware = false;
    bool m_nvOffload = false;
    bool m_brokenAfterStop = false;
    int m_sceneEngine = 0;
    double m_sceneRenderScale = 1.0;
    int m_sceneTextureLimit = 0;
    bool m_sceneShadows = true;
    int m_vramMode = 0;
    int m_videoEngine = 0;
    bool m_videoForceMpv = false;
    bool m_videoSeparateDevice = false; // Mural's player: FFmpeg on its own Vulkan device (0.7 way)
    bool m_sceneMouse = false;
    QString m_audioDevice;
    QVariantList m_span;
    bool spanValid() const;
    QString spanArg() const;
    void applyMpvSpan();
    QByteArray m_mpvBuf;
    int m_videoW = 0, m_videoH = 0;
    bool m_contentReady = true;
    bool m_forceLwe = false;
    QString m_engine;
    int m_cpuLimit = 300;
    int m_cpuOverCount = 0;
    qint64 m_lastCpuTicks = -1;
    qint64 m_lastCpuWall = 0;
    QString m_fallbackNote;

    ProjectInfo m_project;
    State m_state = Idle;
    QPointer<QProcess> m_process;
    QLocalSocket m_mpv;
    QString m_mpvSocketPath;
    QTimer m_mpvConnectTimer, m_memTimer, m_restartTimer;
    QElapsedTimer m_uptime;
    QList<qint64> m_crashTimes;
    int m_restarts = 0;
    int m_overLimitCount = 0;
    bool m_stopping = false;
    bool m_paused = false;
    QStringList m_log;
    QString m_lastError, m_cmdline;
    QVariantMap m_memory;
};
