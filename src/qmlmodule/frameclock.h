#pragma once
#include <QPointer>
#include <QQmlEngine>
#include <QTimer>
#include <QWaylandOutput>

// Paces the wallpaper's clients. Instead of letting them render at the monitor's refresh rate
// (240 Hz on a gaming monitor = wasted GPU), frame callbacks are sent at `fps`. When `running`
// is false no callbacks go out, so clients idle completely.
class FrameClock : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QWaylandOutput *output READ output WRITE setOutput NOTIFY outputChanged)
    Q_PROPERTY(int fps READ fps WRITE setFps NOTIFY fpsChanged)
    Q_PROPERTY(bool running READ running WRITE setRunning NOTIFY runningChanged)

public:
    explicit FrameClock(QObject *parent = nullptr);

    QWaylandOutput *output() const { return m_output; }
    void setOutput(QWaylandOutput *o);
    int fps() const { return m_fps; }
    void setFps(int f);
    bool running() const { return m_running; }
    void setRunning(bool r);

    Q_INVOKABLE void tick();

Q_SIGNALS:
    void outputChanged();
    void fpsChanged();
    void runningChanged();

private:
    void update();
    QPointer<QWaylandOutput> m_output;
    int m_fps = 30;
    bool m_running = true;
    QTimer m_timer;
};
