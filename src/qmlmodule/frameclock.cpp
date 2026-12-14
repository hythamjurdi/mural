#include "frameclock.h"

FrameClock::FrameClock(QObject *parent)
    : QObject(parent)
{
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &FrameClock::tick);
}

void FrameClock::setOutput(QWaylandOutput *o)
{
    if (m_output == o)
        return;
    m_output = o;
    Q_EMIT outputChanged();
    update();
}

void FrameClock::setFps(int f)
{
    f = qBound(1, f, 240);
    if (m_fps == f)
        return;
    m_fps = f;
    Q_EMIT fpsChanged();
    update();
}

void FrameClock::setRunning(bool r)
{
    if (m_running == r)
        return;
    m_running = r;
    Q_EMIT runningChanged();
    update();
}

void FrameClock::update()
{
    if (m_running && m_output) {
        m_timer.start(qMax(1, 1000 / m_fps));
    } else {
        m_timer.stop();
    }
}

void FrameClock::tick()
{
    if (!m_output)
        return;
    m_output->frameStarted();
    m_output->sendFrameCallbacks();
}
