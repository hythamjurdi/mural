#pragma once
#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QTimer>
#include <QVariantMap>

class ScreenController;

// D-Bus API on the session bus: io.github.hythamjurdi.Mural  /Mural
// Used by the Mural app, `muralctl` and anything else (OpenDeck, scripts, KDE shortcuts).
class MuralService : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.hythamjurdi.Mural")

public:
    static MuralService *instance();
    void add(ScreenController *c);
    void remove(ScreenController *c);
    QList<ScreenController *> screens() const;

public Q_SLOTS:
    Q_SCRIPTABLE QString Status();
    Q_SCRIPTABLE QString Diagnostics();
    Q_SCRIPTABLE QString Version() { return QStringLiteral(MURAL_VERSION); }
    Q_SCRIPTABLE void Pause(int screen);
    Q_SCRIPTABLE void Resume(int screen);
    Q_SCRIPTABLE void TogglePause(int screen);
    Q_SCRIPTABLE void Stop(int screen);
    Q_SCRIPTABLE void Next(int screen);
    Q_SCRIPTABLE void Previous(int screen);
    Q_SCRIPTABLE void Random(int screen);
    Q_SCRIPTABLE void ToggleMute(int screen);
    Q_SCRIPTABLE void Reload(int screen);
    Q_SCRIPTABLE void SetWallpaper(int screen, const QString &path);
    Q_SCRIPTABLE void SetMonitoring(bool on);
    Q_SCRIPTABLE void Identify(int screen);

Q_SIGNALS:
    Q_SCRIPTABLE void StatusChanged();

private:
    explicit MuralService(QObject *parent = nullptr);
    template<typename F>
    void forScreens(int screen, F f);
    void ensureRegistered();

    QList<QPointer<ScreenController>> m_screens;
    QTimer m_changeDebounce;
    QTimer m_monitorTimeout;
    bool m_registered = false;
};

// One per screen (created by the wallpaper). Mirrors that screen's state onto D-Bus and
// turns D-Bus calls into signals the wallpaper reacts to.
class ScreenController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString screenName MEMBER m_screenName NOTIFY screenNameChanged)
    Q_PROPERTY(QString title MEMBER m_title NOTIFY titleChanged)
    Q_PROPERTY(QString path MEMBER m_path NOTIFY pathChanged)
    Q_PROPERTY(QString type MEMBER m_type NOTIFY typeChanged)
    Q_PROPERTY(QString state MEMBER m_state NOTIFY stateChanged)
    Q_PROPERTY(QString reason MEMBER m_reason NOTIFY reasonChanged)
    Q_PROPERTY(bool muted MEMBER m_muted NOTIFY mutedChanged)
    Q_PROPERTY(bool audioEnabled MEMBER m_audioEnabled NOTIFY audioEnabledChanged)
    Q_PROPERTY(QVariantMap memory MEMBER m_memory NOTIFY memoryChanged)
    Q_PROPERTY(QString renderMode MEMBER m_renderMode NOTIFY renderModeChanged)
    Q_PROPERTY(QString lastError MEMBER m_lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(QString rendererLog MEMBER m_rendererLog NOTIFY rendererLogChanged)
    Q_PROPERTY(QString commandLine MEMBER m_commandLine NOTIFY commandLineChanged)
    Q_PROPERTY(bool monitoring READ monitoring NOTIFY monitoringChanged)

public:
    explicit ScreenController(QObject *parent = nullptr);
    ~ScreenController() override;
    QVariantMap toMap() const;
    QVariantMap diagnostics() const;
    bool monitoring() const { return m_monitoring; }
    void setMonitoring(bool m);

    // Host-process memory (plasmashell): shown alongside the renderers for context.
    Q_INVOKABLE QVariantMap hostMemory() const;

Q_SIGNALS:
    void changed();
    void screenNameChanged();
    void titleChanged();
    void pathChanged();
    void typeChanged();
    void stateChanged();
    void reasonChanged();
    void mutedChanged();
    void audioEnabledChanged();
    void memoryChanged();
    void renderModeChanged();
    void lastErrorChanged();
    void monitoringChanged();
    void rendererLogChanged();
    void commandLineChanged();
    void pauseRequested();
    void resumeRequested();
    void togglePauseRequested();
    void stopRequested();
    void nextRequested();
    void previousRequested();
    void randomRequested();
    void toggleMuteRequested();
    void reloadRequested();
    void setWallpaperRequested(const QString &path);
    void identifyRequested();

private:
    QString m_screenName, m_title, m_path, m_type, m_state, m_reason, m_renderMode, m_lastError;
    QString m_rendererLog, m_commandLine;
    bool m_muted = true, m_audioEnabled = false, m_monitoring = false;
    QVariantMap m_memory;
};
