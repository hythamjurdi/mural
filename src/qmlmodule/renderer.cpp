#include "renderer.h"
#include "muralconfig.h"
#include "steampaths.h"

#include <QFile>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLibraryInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <QJsonObject>
#include <QStandardPaths>
#include <QUuid>

#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#include <QUrl>

#ifndef MURAL_LIBEXEC_DIR
#define MURAL_LIBEXEC_DIR "/usr/lib/mural"
#endif

namespace {
constexpr int kStartupWindowMs = 6000;   // a crash before this counts as "failed to start"
constexpr int kCrashWindowMs = 120000;   // crash budget window
constexpr int kMaxCrashes = 3;           // crashes in the window before giving up (Broken)

QString findHelper(const QString &name)
{
    const QString local = QCoreApplication::applicationDirPath() + "/" + name;
    if (QFileInfo(local).isExecutable())
        return local;
    const QString libexec = QStringLiteral(MURAL_LIBEXEC_DIR) + "/" + name;
    if (QFileInfo(libexec).isExecutable())
        return libexec;
    return QStandardPaths::findExecutable(name);
}
QString findWebHelper() { return findHelper(QStringLiteral("mural-web")); }

QString runtimeDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    dir += "/mural";
    QDir().mkpath(dir);
    return dir;
}

bool isNvidia()
{
    static const bool nv = QFileInfo::exists(QStringLiteral("/proc/driver/nvidia/version"));
    return nv;
}

QString nvidiaEglVendor()
{
    for (const char *p : {"/usr/share/glvnd/egl_vendor.d/10_nvidia.json", "/etc/glvnd/egl_vendor.d/10_nvidia.json"})
        if (QFileInfo::exists(QString::fromLatin1(p)))
            return QString::fromLatin1(p);
    return {};
}

// CPU time (user+sys, in clock ticks) of a whole process tree
qint64 cpuTicks(const QList<pid_t> &pids)
{
    qint64 total = 0;
    for (pid_t p : pids) {
        QFile f(QStringLiteral("/proc/%1/stat").arg(p));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QByteArray line = f.readAll();
        const int close = line.lastIndexOf(')');
        const QList<QByteArray> fields = line.mid(close + 2).split(' ');
        // fields[0] is state (field 3); utime = field 14, stime = field 15
        total += fields.value(11).toLongLong() + fields.value(12).toLongLong();
    }
    return total;
}

bool isInternalKey(const QString &k)
{
    return k.startsWith(QLatin1String("__")); // Mural's own per-wallpaper settings, not WE properties
}

QVariantMap publicProps(const QVariantMap &in)
{
    QVariantMap out;
    for (auto it = in.cbegin(); it != in.cend(); ++it)
        if (!isInternalKey(it.key()))
            out.insert(it.key(), it.value());
    return out;
}

QString valueToArg(const QVariant &v)
{
    if (v.typeId() == QMetaType::Bool)
        return v.toBool() ? QStringLiteral("1") : QStringLiteral("0");
    return v.toString();
}
} // namespace

Renderer::Renderer(QObject *parent)
    : QObject(parent)
{
    m_mpvConnectTimer.setInterval(150);
    connect(&m_mpvConnectTimer, &QTimer::timeout, this, &Renderer::connectMpv);
    connect(&m_mpv, &QLocalSocket::connected, this, [this] {
        m_mpvConnectTimer.stop();
        applyLiveAudio();
        if (m_paused)
            sendMpv({"set_property", "pause", true});
        m_videoW = m_videoH = 0;
        m_mpvBuf.clear();
        // which decoder mpv really uses, for the log (memory problems are usually decoder-side)
        sendMpv({"observe_property", 3, "hwdec-current"});
        if (spanValid()) {
            sendMpv({"observe_property", 1, "width"});
            sendMpv({"observe_property", 2, "height"});
        }
    });
    connect(&m_mpv, &QLocalSocket::readyRead, this, [this] {
        // only the video size matters (spanning across screens crops it)
        m_mpvBuf += m_mpv.readAll();
        int nl;
        while ((nl = m_mpvBuf.indexOf('\n')) >= 0) {
            const QJsonObject o = QJsonDocument::fromJson(m_mpvBuf.left(nl)).object();
            m_mpvBuf.remove(0, nl + 1);
            if (o.value(QStringLiteral("event")) != QLatin1String("property-change"))
                continue;
            const QString name = o.value(QStringLiteral("name")).toString();
            if (name == QLatin1String("hwdec-current")) {
                const QString dec = o.value(QStringLiteral("data")).toString();
                appendLog(QStringLiteral("[mural] mpv decoder: %1\n").arg(dec.isEmpty() ? QStringLiteral("software") : dec).toUtf8());
                continue;
            }
            if (name == QLatin1String("width"))
                m_videoW = o.value(QStringLiteral("data")).toInt();
            else if (name == QLatin1String("height"))
                m_videoH = o.value(QStringLiteral("data")).toInt();
            else
                continue;
            applyMpvSpan();
        }
        if (m_mpvBuf.size() > 1 << 20)
            m_mpvBuf.clear();
    });

    connect(&m_memTimer, &QTimer::timeout, this, &Renderer::refreshMemory);
    m_resizeTimer.setSingleShot(true);
    m_resizeTimer.setInterval(700);
    connect(&m_resizeTimer, &QTimer::timeout, this, [this] {
        // Scenes render into a fixed-size window: restart only if the size really changed.
        if (m_process && m_project.type == QLatin1String("scene") && m_size != m_launchSize)
            restart();
    });
    m_restartTimer.setSingleShot(true);
    connect(&m_restartTimer, &QTimer::timeout, this, &Renderer::launch);
}

Renderer::~Renderer()
{
    // Never block plasmashell here: normal shutdown went through stop() already, so anything
    // still alive is killed outright (PR_SET_PDEATHSIG covers plasmashell itself exiting).
    m_stopping = true;
    if (m_process) {
        m_process->disconnect(this);
        signalGroup(SIGCONT);
        signalGroup(SIGKILL);
        m_process->waitForFinished(150);
        delete m_process;
    }
}

void Renderer::setState(State s)
{
    if (m_state == s)
        return;
    m_state = s;
    Q_EMIT stateChanged();
    updateMemoryTimer();
}

bool Renderer::kdeSceneRendererAvailable()
{
    // Mural ships its own scene renderer inside mural-scene
    return !findHelper(QStringLiteral("mural-scene")).isEmpty();
}

void Renderer::setSize(const QSize &s)
{
    if (m_size == s)
        return;
    m_size = s;
    Q_EMIT settingsChanged();
    if (m_process)
        m_resizeTimer.start();
}

void Renderer::setSource(const QString &s)
{
    if (m_source == s)
        return;
    m_source = s;
    m_project = Projects::read(s);
    m_effVideoOutput = -1;
    m_videoForceMpv = false;
    m_videoSeparateDevice = false;
    m_effWebMode = -1;
    m_effSoftware = false;
    m_nvOffload = false;
    m_forceLwe = false;
    m_fallbackNote.clear();
    m_crashTimes.clear();
    Q_EMIT sourceChanged();
    Q_EMIT projectChanged();
}

void Renderer::setMuted(bool m)
{
    if (m_muted == m)
        return;
    m_muted = m;
    Q_EMIT mutedChanged();
    applyLiveAudio();
}

void Renderer::setVolume(int v)
{
    v = qBound(0, v, 100);
    if (m_volume == v)
        return;
    m_volume = v;
    Q_EMIT volumeChanged();
    applyLiveAudio();
}

void Renderer::setSpeed(double s)
{
    if (qFuzzyCompare(m_speed, s))
        return;
    m_speed = s;
    Q_EMIT speedChanged();
    if (m_engine == QLatin1String("mpv"))
        sendMpv({"set_property", "speed", s});
    else if (m_process && m_project.type == QLatin1String("video"))
        restart(); // Mural's video player takes the speed at start
}

void Renderer::setUserProperties(const QVariantMap &p)
{
    if (m_userProps == p)
        return;
    m_userProps = p;
    Q_EMIT userPropertiesChanged();
    if (!m_process || m_state == Stopped)
        return;
    if (m_project.type == QLatin1String("web"))
        sendWeb({{"cmd", "props"}, {"props", publicProps(p)}});
    else if (m_project.type == QLatin1String("scene")) {
        // A scene is rebuilt with the new properties either way; a fresh process is the most
        // reliable way (and its shaders are cached by now).
        appendLog(QByteArray("[mural] wallpaper settings changed, reloading the scene\n"));
        restart();
    }
}

void Renderer::setMonitorMemory(bool m)
{
    if (m_monitorMemory == m)
        return;
    m_monitorMemory = m;
    Q_EMIT monitorMemoryChanged();
    updateMemoryTimer();
    if (m)
        refreshMemory();
}

void Renderer::updateMemoryTimer()
{
    const bool alive = m_process && (m_state == Running || m_state == Paused || m_state == Starting);
    int interval = 0;
    if (alive && m_monitorMemory)
        interval = 1000;
    else if (alive && (m_memoryLimitMb > 0 || m_cpuLimit > 0))
        interval = 5000; // health check: memory cap + runaway CPU guard
    if (interval == 0) {
        m_memTimer.stop();
    } else if (m_memTimer.interval() != interval || !m_memTimer.isActive()) {
        m_memTimer.start(interval);
    }
}

void Renderer::refreshMemory()
{
    if (!m_process || m_process->processId() <= 0) {
        if (!m_memory.isEmpty()) {
            m_memory.clear();
            Q_EMIT memoryChanged();
        }
        return;
    }
    const QList<pid_t> tree = MemoryProbe::processTree(pid_t(m_process->processId()));
    const MemoryProbe::Usage u = MemoryProbe::measureTree(pid_t(m_process->processId()));
    m_memory = MemoryProbe::toMap(u);

    // CPU % of the whole tree since the last check (100 = one full core)
    const qint64 ticks = cpuTicks(tree);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    double cpu = -1;
    if (m_lastCpuTicks >= 0 && now > m_lastCpuWall && ticks >= m_lastCpuTicks) {
        static const long hz = sysconf(_SC_CLK_TCK);
        cpu = 100.0 * double(ticks - m_lastCpuTicks) / double(hz) / (double(now - m_lastCpuWall) / 1000.0);
    }
    m_lastCpuTicks = ticks;
    m_lastCpuWall = now;
    m_memory["cpu"] = cpu;
    Q_EMIT memoryChanged();

    // Runaway CPU guard: a wallpaper should never use several cores. That only happens when the
    // GPU isn't being used (software rendering) — stop it instead of melting the CPU.
    if (m_cpuLimit > 0 && m_state == Running && cpu > m_cpuLimit && m_uptime.elapsed() > 8000) {
        if (++m_cpuOverCount >= 3) {
            m_cpuOverCount = 0;
            m_lastError = tr("Stopped: it used %1% CPU (100% = one core). This usually means it is not "
                             "rendering on the GPU. Check Advanced → Detected setup, or run 'muralctl diag'.")
                              .arg(int(cpu));
            Q_EMIT logChanged();
            appendLog(QByteArray("[mural] runaway CPU, stopping renderer\n"));
            m_stopping = true;
            m_brokenAfterStop = true;
            signalGroup(SIGCONT);
            signalGroup(SIGKILL);
            MuralConfig::instance()->markBroken(m_project.id);
            m_restartTimer.stop();
            return;
        }
    } else {
        m_cpuOverCount = 0;
    }

    // Optional hard cap: restart a wallpaper that keeps growing (leaky web wallpapers).
    if (m_memoryLimitMb > 0 && m_state == Running) {
        if (u.pssBytes > qint64(m_memoryLimitMb) * 1024 * 1024) {
            if (++m_overLimitCount >= 2) {
                m_overLimitCount = 0;
                appendLog(QByteArray("[mural] memory limit exceeded, restarting renderer\n"));
                restart();
            }
        } else {
            m_overLimitCount = 0;
        }
    }
}

// ---------------------------------------------------------------------------------------

void Renderer::start()
{
    m_paused = false;
    if (m_process && (m_state == Running || m_state == Starting))
        return;
    if (m_process && m_state == Paused) {
        resume();
        return;
    }
    if (!m_project.valid) {
        m_project = Projects::read(m_source);
        Q_EMIT projectChanged();
    }
    if (!m_project.valid) {
        m_lastError = tr("Wallpaper not found: %1").arg(m_source);
        Q_EMIT logChanged();
        setState(Missing);
        return;
    }
    if (!m_project.supported || m_project.type == QLatin1String("image")) {
        setState(Unsupported);
        return;
    }
    if (m_socket.isEmpty()) {
        // No compositor yet: never let a client fall back to the real desktop.
        m_lastError = tr("Compositor not ready");
        return;
    }
    if (MuralConfig::instance()->isBroken(m_project.id)) {
        m_lastError = tr("This wallpaper crashed repeatedly and was disabled. Re-enable it in Advanced settings.");
        Q_EMIT logChanged();
        setState(Broken);
        return;
    }
    launch();
}

void Renderer::launch()
{
    if (m_process) {
        // Shouldn't happen; make sure the old one is gone.
        m_stopping = true;
        signalGroup(SIGKILL);
        m_process->disconnect(this);
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_stopping = false;

    QString program;
    QStringList args;
    QProcessEnvironment env;
    if (!buildCommand(program, args, env)) {
        setState(Unsupported);
        return;
    }
    // Mural's scene renderer says when it has drawn; until then the preview stays up.
    const bool waitForFrame = m_engine == QLatin1String("kde-scene");
    if (m_contentReady == waitForFrame) {
        m_contentReady = !waitForFrame;
        Q_EMIT contentReadyChanged();
    }

    auto *proc = new QProcess(this);
    proc->setProgram(program);
    proc->setArguments(args);
    proc->setProcessEnvironment(env);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    proc->setWorkingDirectory(QFileInfo(m_project.entryFile).absolutePath());
    proc->setChildProcessModifier([] {
        // Own process group so pause/stop reach every helper child, and die with plasmashell.
        ::setsid();
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
    });
    connect(proc, &QProcess::readyRead, this, [this, proc] { appendLog(proc->readAll()); });
    connect(proc, &QProcess::finished, this, &Renderer::onFinished);
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            m_lastError = tr("Could not start %1 (%2). Is it installed?").arg(proc->program(), proc->errorString());
            Q_EMIT logChanged();
            if (proc == m_process)
                m_process = nullptr;
            proc->deleteLater();
            setState(Unsupported);
        }
    });
    connect(proc, &QProcess::started, this, [this, proc] {
        if (proc != m_process)
            return;
        if (m_engine == QLatin1String("mpv"))
            m_mpvConnectTimer.start();
        setState(Running);
        if (m_paused) {
            m_state = Running; // let pause() apply
            pause();
        }
        refreshMemory();
    });
    m_process = proc;
    m_cmdline = program + ' ' + args.join(' ');
    m_lastError.clear();
    m_lastCpuTicks = -1;
    m_cpuOverCount = 0;
    m_uptime.start();
    setState(Starting);
    proc->start(); // asynchronous: never block plasmashell
}

bool Renderer::buildCommand(QString &program, QStringList &args, QProcessEnvironment &env)
{
    env = QProcessEnvironment::systemEnvironment();
    // Clients must only ever see our private socket (never the real desktop, never X11).
    env.remove(QStringLiteral("DISPLAY"));
    env.remove(QStringLiteral("WAYLAND_SOCKET"));
    env.remove(QStringLiteral("QT_WAYLAND_SHELL_INTEGRATION"));
    env.remove(QStringLiteral("QT_WAYLAND_HARDWARE_INTEGRATION"));
    // Qt clients ask the compositor which client-side buffer plugin to load. Mural's own dmabuf
    // plugin ("mural-linux-dmabuf") has no client-side counterpart; Qt only maps its own
    // "linux-dmabuf-unstable-v1" to wayland-egl, so without this the renderers found no plugin
    // and crashed. wayland-egl is what they always used.
    env.insert(QStringLiteral("QT_WAYLAND_CLIENT_BUFFER_INTEGRATION"), QStringLiteral("wayland-egl"));
    env.insert(QStringLiteral("WAYLAND_DISPLAY"), m_socket);
    if (!m_audioDevice.isEmpty())
        env.insert(QStringLiteral("MURAL_AUDIO_DEVICE"), m_audioDevice);
    else
        env.remove(QStringLiteral("MURAL_AUDIO_DEVICE"));
    env.insert(QStringLiteral("XDG_SESSION_TYPE"), QStringLiteral("wayland"));
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("wayland"));
    env.insert(QStringLiteral("SDL_VIDEODRIVER"), QStringLiteral("wayland"));
    env.insert(QStringLiteral("GDK_BACKEND"), QStringLiteral("wayland"));
    env.insert(QStringLiteral("PULSE_PROP"), QStringLiteral("application.id=mural media.role=video"));

    const bool software = m_software || m_effSoftware;
    if (software) {
        // Only ever when the user picked software rendering explicitly; capped so it can't eat every core.
        env.insert(QStringLiteral("LIBGL_ALWAYS_SOFTWARE"), QStringLiteral("1"));
        env.insert(QStringLiteral("__GLX_VENDOR_LIBRARY_NAME"), QStringLiteral("mesa"));
        env.insert(QStringLiteral("__EGL_VENDOR_LIBRARY_FILENAMES"), QStringLiteral("/usr/share/glvnd/egl_vendor.d/50_mesa.json"));
        env.insert(QStringLiteral("GALLIUM_DRIVER"), QStringLiteral("llvmpipe"));
        env.insert(QStringLiteral("LP_NUM_THREADS"), QStringLiteral("4"));
    } else if (isNvidia()) {
        // Use NVIDIA's EGL only. If it can't drive the display the renderer fails loudly
        // (and Mural tries the next option) instead of silently falling back to Mesa's CPU renderer.
        const QString vendor = nvidiaEglVendor();
        if (!vendor.isEmpty())
            env.insert(QStringLiteral("__EGL_VENDOR_LIBRARY_FILENAMES"), vendor);
        env.insert(QStringLiteral("__GLX_VENDOR_LIBRARY_NAME"), QStringLiteral("nvidia"));
        if (m_nvOffload) {
            // Tells egl-wayland to render on the NVIDIA GPU even if it can't identify the compositor's GPU.
            env.insert(QStringLiteral("__NV_PRIME_RENDER_OFFLOAD"), QStringLiteral("1"));
            env.insert(QStringLiteral("__VK_LAYER_NV_optimus"), QStringLiteral("NVIDIA_only"));
        }
    }

    const int w = qMax(64, m_size.width()), h = qMax(64, m_size.height());
    m_launchSize = m_size;
    const QString type = m_project.type;

    if (type == QLatin1String("video") && m_videoEngine == 0 && !m_audioEnabled && !m_videoForceMpv
        && kdeSceneRendererAvailable()) {
        // Mural's own video player: the scene renderer plays the file as a one-layer scene,
        // decoding on the GPU through Vulkan Video. Far lighter than a separate mpv (no OpenGL
        // video output, no CUDA, no player scripts), and shown the way scenes are. No sound:
        // videos with sound turned on use mpv.
        m_engine = QStringLiteral("kde-scene");
        program = findHelper(QStringLiteral("mural-scene"));
        args << "--video" << m_project.entryFile << "--assets" << SteamPaths::assetsDir()
             << "--width" << QString::number(w) << "--height" << QString::number(h)
             << "--fps" << "0" // the video's own frame rate
             << "--fill" << QString::number(m_scaling == 1 ? 1 : m_scaling == 2 ? 0 : 2)
             << "--speed" << QString::number(m_speed) << "--muted" << "--no-media";
        if (spanValid())
            args << "--span" << spanArg();
        else if (m_scaling == 0 && m_anchor != 0)
            args << "--align" << alignArg();
        if (lowVramActive())
            args << "--low-vram";
        if (!MuralConfig::instance()->lockdown())
            args << "--no-lockdown";
        env.insert(QStringLiteral("QSG_RHI_BACKEND"), QStringLiteral("opengl"));
        // Decoding normally runs on the renderer's own Vulkan device (frames never leave the
        // GPU); if that failed, FFmpeg gets a device of its own as in 0.7.
        if (m_videoSeparateDevice)
            env.insert(QStringLiteral("MURAL_VIDEO_SEPARATE_DEVICE"), QStringLiteral("1"));
        return true;
    }
    if (type == QLatin1String("video")) {
        m_engine = QStringLiteral("mpv");
        program = QStandardPaths::findExecutable(QStringLiteral("mpv"));
        if (program.isEmpty()) {
            m_lastError = tr("mpv is not installed");
            return false;
        }
        m_mpvSocketPath = runtimeDir() + "/mpv-" + QUuid::createUuid().toString(QUuid::Id128).left(12) + ".sock";
        int vo = m_effVideoOutput >= 0 ? m_effVideoOutput : m_videoOutput;
        if (software)
            vo = 3;
        args << "--no-config" << "--msg-level=all=warn" << "--idle=no" << "--loop-file=inf" << "--force-window=yes"
             << "--no-osc" << "--osd-level=0" << "--no-input-default-bindings" << "--input-vo-keyboard=no"
             << "--no-input-cursor" << "--cursor-autohide=always" << "--fs"
             << "--title=mural" << "--audio-client-name=mural"
             << "--input-ipc-server=" + m_mpvSocketPath
             // RAM: local files need no network cache; keep demuxer buffers tiny (default is 150 MiB).
             << "--cache=no" << "--demuxer-max-bytes=8MiB" << "--demuxer-max-back-bytes=0"
             << "--hr-seek=no" << "--framedrop=vo"
             << "--speed=" + QString::number(m_speed);
        // NVIDIA: gpu-next's OpenGL output leaks ~0.3 MiB/s whatever the decoder (measured:
        // nvdec, nvdec-copy and software all +0.31 MiB/s), and its Vulkan output, flat in a
        // KWin window, shows nothing inside Mural's compositor (NVIDIA's Vulkan WSI needs more
        // than Qt's compositor offers). "Automatic" there is mpv's classic OpenGL renderer
        // (--vo=gpu) with NVDEC; an OpenGL choice also gets NVDEC rather than VA-API.
        const bool nvidia = QFile::exists(QStringLiteral("/proc/driver/nvidia/version"));
        if (vo == 0 && nvidia)
            vo = 1;
        switch (vo) {
        case 1: args << "--vo=gpu" << "--gpu-context=wayland"; break;
        case 2: args << "--vo=gpu-next" << "--gpu-api=vulkan" << "--gpu-context=waylandvk"; break;
        case 3: args << "--vo=wlshm"; break;
        default: args << "--vo=gpu-next" << "--gpu-context=wayland"; break;
        }
        QString hwdec = m_hwdec.isEmpty() ? QStringLiteral("auto-safe") : m_hwdec;
        if (hwdec == QLatin1String("auto-safe") && nvidia)
            hwdec = vo == 2 ? QStringLiteral("vulkan,nvdec,auto-safe") : QStringLiteral("nvdec,auto-safe");
        args << "--hwdec=" + (vo == 3 ? QStringLiteral("no") : hwdec);
        switch (m_scaling) {
        case 1: args << "--panscan=0"; break;
        case 2: args << "--keepaspect=no"; break;
        default:
            args << "--panscan=1.0";
            if (m_anchor != 0) { // mpv: -1 left/top .. 1 right/bottom
                const int ax = m_anchor == 3 ? -1 : m_anchor == 4 ? 1 : 0;
                const int ay = m_anchor == 1 ? -1 : m_anchor == 2 ? 1 : 0;
                args << QStringLiteral("--video-align-x=%1").arg(ax) << QStringLiteral("--video-align-y=%1").arg(ay);
            }
            break;
        }
        if (!m_audioEnabled)
            args << "--aid=no" << "--audio=no"; // no audio decoding or audio stream at all
        else
            args << QStringLiteral("--volume=%1").arg(m_volume) << QStringLiteral("--mute=%1").arg(m_muted ? "yes" : "no");
        args << "--" << m_project.entryFile;
        return true;
    }

    if (type == QLatin1String("scene")) {
        // Mural's own scene renderer (mural-scene) is the default; linux-wallpaperengine is only used when it's installed
        // AND explicitly chosen (Mural never falls back to it on its own).
        const bool kde = kdeSceneRendererAvailable();
        const bool lwe = !QStandardPaths::findExecutable(MuralConfig::instance()->sceneRendererBinary()).isEmpty();
        const bool useKde = kde && !(m_sceneEngine == 1 && lwe);
        if (useKde) {
            m_engine = QStringLiteral("kde-scene");
            program = findHelper(QStringLiteral("mural-scene"));
            args << "--source" << m_project.entryFile << "--assets" << SteamPaths::assetsDir()
                 << "--width" << QString::number(w) << "--height" << QString::number(h)
                 << "--fps" << QString::number(qBound(1, m_fps, 240))
                 << "--fill" << QString::number(m_scaling == 1 ? 1 : m_scaling == 2 ? 0 : 2)
                 << "--speed" << QString::number(m_speed) << "--volume" << QString::number(m_volume);
            if (!m_audioEnabled || m_muted)
                args << "--muted";
            if (m_sceneRenderScale < 0.999)
                args << "--render-scale" << QString::number(m_sceneRenderScale);
            if (!spanValid() && m_scaling == 0 && m_anchor != 0)
                args << "--align" << alignArg();
            if (m_sceneMouse)
                args << "--mouse";
            if (spanValid())
                args << "--span" << spanArg();
            if (m_sceneTextureLimit > 0)
                env.insert(QStringLiteral("MURAL_TEXTURE_LIMIT"), QString::number(m_sceneTextureLimit));
            if (!m_sceneShadows)
                env.insert(QStringLiteral("MURAL_NO_SHADOWS"), QStringLiteral("1"));
            if (lowVramActive())
                args << "--low-vram";
            if (!MuralConfig::instance()->lockdown())
                args << "--no-lockdown";
            const QVariantMap pub = publicProps(m_userProps);
            if (!pub.isEmpty())
                args << "--props" << QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(pub)).toJson(QJsonDocument::Compact));
            env.insert(QStringLiteral("QSG_RHI_BACKEND"), QStringLiteral("opengl"));
            return true;
        }
        if (!lwe || m_sceneEngine != 1) {
            m_lastError = tr("mural-scene (Mural's scene renderer) is missing; reinstall Mural");
            return false;
        }
        m_engine = QStringLiteral("linux-wallpaperengine");
        program = QStandardPaths::findExecutable(MuralConfig::instance()->sceneRendererBinary());
        args << "--window" << QStringLiteral("0x0x%1x%2").arg(w).arg(h);
        args << "--scaling" << (m_scaling == 1 ? "fit" : m_scaling == 2 ? "stretch" : "fill");
        args << "--fps" << QString::number(qBound(1, m_fps, 240));
        args << "--no-fullscreen-pause"; // Mural decides when to pause / stop
        if (!m_audioEnabled || m_muted)
            args << "--silent";
        else
            args << "--volume" << QString::number(m_volume);
        if (!m_engineAutoMute)
            args << "--noautomute";
        if (!m_audioReactive)
            args << "--no-audio-processing";
        if (m_noParticles)
            args << "--disable-particles";
        if (m_noParallax)
            args << "--disable-parallax";
        args << "--disable-mouse";
        const QString assets = SteamPaths::assetsDir();
        if (!assets.isEmpty())
            args << "--assets-dir" << assets;
        for (auto it = m_userProps.cbegin(); it != m_userProps.cend(); ++it)
            if (!isInternalKey(it.key()))
                args << "--set-property" << it.key() + "=" + valueToArg(it.value());
        args << m_project.path;
        return true;
    }

    if (type == QLatin1String("web")) {
        m_engine = QStringLiteral("mural-web");
        program = findWebHelper();
        if (program.isEmpty()) {
            m_lastError = tr("mural-web helper not found");
            return false;
        }
        const int mode = m_effWebMode >= 0 ? m_effWebMode : m_webMemoryMode;
        args << "--url" << QUrl::fromLocalFile(m_project.entryFile).toString()
             << "--width" << QString::number(w) << "--height" << QString::number(h)
             << "--fps" << QString::number(qBound(1, m_fps, 240))
             << "--memory-mode" << QString::number(mode)
             << "--volume" << QString::number(m_volume);
        if (m_sceneRenderScale < 0.999)
            args << "--render-scale" << QString::number(m_sceneRenderScale);
        if (!m_audioEnabled || m_muted)
            args << "--muted";
        if (m_audioReactive)
            args << "--audio-reactive";
        if (software)
            args << "--software";
        if (spanValid())
            args << "--span" << spanArg();
        const QVariantMap pub = publicProps(m_userProps);
        if (!pub.isEmpty())
            args << "--props" << QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(pub)).toJson(QJsonDocument::Compact));
        env.insert(QStringLiteral("QSG_RHI_BACKEND"), software ? QStringLiteral("software") : QStringLiteral("opengl"));
        return true;
    }
    m_lastError = tr("Wallpaper type '%1' is not supported on Linux").arg(type);
    return false;
}

void Renderer::onFinished(int code, QProcess::ExitStatus status)
{
    QProcess *proc = qobject_cast<QProcess *>(sender());
    if (proc && proc != m_process)
        return;
    const qint64 up = m_uptime.isValid() ? m_uptime.elapsed() : 0;
    m_mpvConnectTimer.stop();
    m_mpv.abort();
    if (proc) {
        appendLog(proc->readAll());
        proc->deleteLater();
    }
    m_process = nullptr;
    m_memory.clear();
    Q_EMIT memoryChanged();

    if (m_stopping) {
        m_stopping = false;
        if (m_brokenAfterStop) {
            m_brokenAfterStop = false;
            setState(Broken);
            Q_EMIT broken(m_lastError);
            return;
        }
        setState(Stopped);
        return;
    }

    const QString reason = status == QProcess::CrashExit ? tr("renderer crashed") : tr("renderer exited with code %1").arg(code);
    m_lastError = reason + (m_log.isEmpty() ? QString() : ": " + m_log.last());
    Q_EMIT logChanged();
    Q_EMIT crashed(reason);

    // Failed right at startup: try a safer configuration before counting it as a crash.
    if (up < kStartupWindowMs && m_autoFallback && tryFallback()) {
        setState(Crashed);
        m_restartTimer.start(300);
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_crashTimes << now;
    while (!m_crashTimes.isEmpty() && now - m_crashTimes.first() > kCrashWindowMs)
        m_crashTimes.removeFirst();

    if (m_crashTimes.size() >= kMaxCrashes) {
        MuralConfig::instance()->markBroken(m_project.id);
        setState(Broken);
        Q_EMIT broken(m_lastError);
        return;
    }
    setState(Crashed);
    ++m_restarts;
    static const int backoff[] = {1000, 3000, 8000};
    m_restartTimer.start(backoff[qMin(int(m_crashTimes.size()) - 1, 2)]);
}

bool Renderer::tryFallback()
{
    // Never falls back to CPU rendering on its own: at 3440x1440 that burns many cores.
    const QString type = m_project.type;
    const bool canOffload = isNvidia() && !m_nvOffload && !m_software;
    if (type == QLatin1String("video") && m_engine == QLatin1String("kde-scene")) {
        // Mural's own video player failed: first decode on a separate device, then mpv
        if (!m_videoSeparateDevice) {
            m_videoSeparateDevice = true;
            m_fallbackNote = tr("shared-GPU video decoding failed, using a separate decoder device");
            return true;
        }
        m_videoForceMpv = true;
        m_fallbackNote = tr("Mural's video player failed, using mpv");
        return true;
    }
    if (type == QLatin1String("video")) {
        const int cur = m_effVideoOutput >= 0 ? m_effVideoOutput : m_videoOutput;
        if (cur == 0 || cur == 2) {
            m_effVideoOutput = 1;
            m_fallbackNote = tr("gpu-next output failed, using the OpenGL output");
            return true;
        }
        if (canOffload) {
            m_nvOffload = true;
            m_fallbackNote = tr("using NVIDIA render-offload mode");
            return true;
        }
        return false;
    }
    if (type == QLatin1String("web")) {
        if (canOffload) {
            m_nvOffload = true;
            m_fallbackNote = tr("using NVIDIA render-offload mode");
            return true;
        }
        const int cur = m_effWebMode >= 0 ? m_effWebMode : m_webMemoryMode;
        if (cur > 0) {
            m_effWebMode = cur - 1;
            m_fallbackNote = tr("low-memory web mode failed, using a safer mode");
            return true;
        }
        return false;
    }
    if (type == QLatin1String("scene") && canOffload) {
        m_nvOffload = true;
        m_fallbackNote = tr("using NVIDIA render-offload mode");
        return true;
    }
    return false;
}

void Renderer::stop()
{
    m_restartTimer.stop();
    m_mpvConnectTimer.stop();
    if (!m_process) {
        if (m_state != Broken && m_state != Unsupported && m_state != Missing)
            setState(Stopped);
        return;
    }
    m_stopping = true;
    signalGroup(SIGCONT);
    signalGroup(SIGTERM);
    QPointer<QProcess> proc = m_process;
    QTimer::singleShot(2000, this, [this, proc] {
        if (proc && proc->state() != QProcess::NotRunning) {
            const pid_t pgid = pid_t(proc->processId());
            if (pgid > 0)
                ::kill(-pgid, SIGKILL);
        }
    });
}

void Renderer::pause()
{
    m_paused = true;
    if (!m_process || m_state == Paused)
        return;
    const QString type = m_project.type;
    if (m_engine == QLatin1String("mpv"))
        sendMpv({"set_property", "pause", true});
    else if (type == QLatin1String("web") || m_engine == QLatin1String("kde-scene"))
        sendWeb({{"cmd", "pause"}});
    else
        signalGroup(SIGSTOP); // linux-wallpaperengine: freeze the whole process group, zero CPU/GPU
    setState(Paused);
}

void Renderer::resume()
{
    m_paused = false;
    if (!m_process) {
        if (m_state == Stopped || m_state == Idle || m_state == Crashed)
            start();
        return;
    }
    if (m_state != Paused)
        return;
    const QString type = m_project.type;
    if (m_engine == QLatin1String("mpv"))
        sendMpv({"set_property", "pause", false});
    else if (type == QLatin1String("web") || m_engine == QLatin1String("kde-scene"))
        sendWeb({{"cmd", "resume"}});
    else
        signalGroup(SIGCONT);
    setState(Running);
}

void Renderer::restart()
{
    const bool wasPaused = m_paused;
    m_restartTimer.stop();
    if (m_process) {
        QProcess *old = m_process;
        m_process = nullptr;
        old->disconnect(this);
        const pid_t pgid = pid_t(old->processId());
        if (pgid > 0) {
            ::kill(-pgid, SIGCONT);
            ::kill(-pgid, SIGTERM);
        }
        connect(old, &QProcess::finished, old, &QObject::deleteLater);
        QTimer::singleShot(2000, old, [old, pgid] {
            if (old->state() != QProcess::NotRunning && pgid > 0)
                ::kill(-pgid, SIGKILL);
        });
    }
    m_mpv.abort();
    m_paused = wasPaused;
    m_stopping = false;
    launch();
}

void Renderer::signalGroup(int sig)
{
    if (!m_process)
        return;
    const pid_t pgid = pid_t(m_process->processId());
    if (pgid > 0)
        ::kill(-pgid, sig);
}

// ---- control channels -------------------------------------------------------------------

void Renderer::connectMpv()
{
    if (m_mpv.state() != QLocalSocket::UnconnectedState)
        return;
    if (!m_process || m_uptime.elapsed() > 10000) {
        m_mpvConnectTimer.stop();
        return;
    }
    if (QFileInfo::exists(m_mpvSocketPath))
        m_mpv.connectToServer(m_mpvSocketPath);
}

void Renderer::sendMpv(const QVariantList &command)
{
    if (m_mpv.state() != QLocalSocket::ConnectedState)
        return;
    QJsonObject o;
    o["command"] = QJsonArray::fromVariantList(command);
    m_mpv.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
    m_mpv.flush();
}

void Renderer::sendWeb(const QVariantMap &msg)
{
    if (!m_process || m_process->state() != QProcess::Running)
        return;
    m_process->write(QJsonDocument(QJsonObject::fromVariantMap(msg)).toJson(QJsonDocument::Compact) + '\n');
}

void Renderer::applyLiveAudio()
{
    if (!m_process)
        return;
    const QString type = m_project.type;
    if (m_engine == QLatin1String("mpv") && m_audioEnabled) {
        sendMpv({"set_property", "volume", m_volume});
        sendMpv({"set_property", "mute", m_muted});
    } else if (type == QLatin1String("web") || m_engine == QLatin1String("kde-scene")) {
        sendWeb({{"cmd", "audio"}, {"muted", m_muted || !m_audioEnabled}, {"volume", m_volume}});
    }
    // scenes: linux-wallpaperengine has no live control; its own auto-mute covers other audio.
}

void Renderer::appendLog(const QByteArray &data)
{
    if (data.isEmpty())
        return;
    for (const QByteArray &line : data.split('\n')) {
        const QString l = QString::fromUtf8(line).trimmed();
        if (l.isEmpty())
            continue;
        if (l == QLatin1String("MURAL_READY")) {
            if (!m_contentReady) {
                m_contentReady = true;
                Q_EMIT contentReadyChanged();
            }
            continue;
        }
        m_log << l;
    }
    while (m_log.size() > 120)
        m_log.removeFirst();
    Q_EMIT logChanged();
}

// Scaling and anchor are fixed when a renderer starts: restart it so a change shows right away
void Renderer::setScaling(int v)
{
    if (v == m_scaling)
        return;
    m_scaling = v;
    Q_EMIT settingsChanged();
    if (m_process && m_engine != QLatin1String("mural-web")) // web pages always fill the screen
        restart();
}

void Renderer::setAnchor(int v)
{
    v = qBound(0, v, 4);
    if (v == m_anchor)
        return;
    m_anchor = v;
    Q_EMIT settingsChanged();
    if (m_process && m_scaling == 0 && m_engine != QLatin1String("mural-web")) // only matters when cropping
        restart();
}

QString Renderer::alignArg() const
{
    const double x = m_anchor == 3 ? 0.0 : m_anchor == 4 ? 1.0 : 0.5;
    const double y = m_anchor == 1 ? 0.0 : m_anchor == 2 ? 1.0 : 0.5;
    return QString::number(x) + QLatin1Char(',') + QString::number(y);
}

void Renderer::setSceneRenderScale(double v)
{
    v = qBound(0.25, v, 1.0);
    if (qFuzzyCompare(v, m_sceneRenderScale))
        return;
    m_sceneRenderScale = v;
    Q_EMIT settingsChanged();
    if (m_process && (m_engine == QLatin1String("kde-scene") || m_engine == QLatin1String("mural-web")))
        restart(); // the render size is fixed when the renderer starts
}

void Renderer::setSceneTextureLimit(int v)
{
    v = v <= 0 ? 0 : qBound(512, v, 16384);
    if (v == m_sceneTextureLimit)
        return;
    m_sceneTextureLimit = v;
    Q_EMIT settingsChanged();
    if (m_process && m_engine == QLatin1String("kde-scene"))
        restart(); // textures are loaded when the scene starts
}

void Renderer::setVideoEngine(int v)
{
    if (v == m_videoEngine)
        return;
    m_videoEngine = v;
    Q_EMIT settingsChanged();
    if (m_process && m_project.type == QLatin1String("video"))
        restart();
}

double Renderer::cardVram()
{
    static const double total = MemoryProbe::gpuDevice().value(QStringLiteral("total")).toDouble();
    return total;
}

bool Renderer::lowVramActive() const
{
    if (m_vramMode == 2)
        return true;
    if (m_vramMode == 1)
        return false;
    // Automatic: graphics cards with 8 GB or less, and integrated GPUs (whose video memory is
    // shared system memory; Intel reports no total). NVIDIA always reports one.
    const double total = cardVram();
    if (total > 0)
        return total <= 8.5 * 1024 * 1024 * 1024;
    return !isNvidia();
}

void Renderer::setVramMode(int v)
{
    if (v == m_vramMode)
        return;
    const bool was = lowVramActive();
    m_vramMode = v;
    Q_EMIT settingsChanged();
    if (was != lowVramActive() && m_process && m_engine == QLatin1String("kde-scene"))
        restart();
}

void Renderer::setSceneShadows(bool v)
{
    if (v == m_sceneShadows)
        return;
    m_sceneShadows = v;
    Q_EMIT settingsChanged();
    if (m_process && m_engine == QLatin1String("kde-scene"))
        restart(); // shadow maps are set up when the scene starts
}

void Renderer::setSceneMouse(bool v)
{
    if (v == m_sceneMouse)
        return;
    m_sceneMouse = v;
    Q_EMIT settingsChanged();
    if (m_process && m_engine == QLatin1String("kde-scene"))
        restart();
}

void Renderer::setAudioDevice(const QString &v)
{
    if (v == m_audioDevice)
        return;
    m_audioDevice = v;
    Q_EMIT settingsChanged();
    // only audio-reactive scenes and web pages capture
    if (m_process && m_audioReactive && (m_engine == QLatin1String("kde-scene") || m_engine == QLatin1String("mural-web")))
        restart();
}

void Renderer::pointer(double x, double y)
{
    if (!m_sceneMouse || !m_process || (m_engine != QLatin1String("kde-scene") && m_engine != QLatin1String("mural-web")) || m_paused)
        return;
    sendWeb({{"cmd", "pointer"}, {"x", qBound(0.0, x, 1.0)}, {"y", qBound(0.0, y, 1.0)}});
}

void Renderer::click(double x, double y)
{
    // web pages normally get the button going down and up (press/release); a click is sent only
    // when the desktop let the tap through but not the press (see WallpaperView.clickAt)
    if (!m_sceneMouse || !m_process || (m_engine != QLatin1String("kde-scene") && m_engine != QLatin1String("mural-web")) || m_paused)
        return;
    sendWeb({{"cmd", "click"}, {"x", qBound(0.0, x, 1.0)}, {"y", qBound(0.0, y, 1.0)}});
}

void Renderer::press(double x, double y)
{
    if (!m_sceneMouse || !m_process || m_engine != QLatin1String("mural-web") || m_paused)
        return;
    sendWeb({{"cmd", "down"}, {"x", qBound(0.0, x, 1.0)}, {"y", qBound(0.0, y, 1.0)}});
}

void Renderer::release(double x, double y)
{
    if (!m_sceneMouse || !m_process || m_engine != QLatin1String("mural-web"))
        return;
    sendWeb({{"cmd", "up"}, {"x", qBound(0.0, x, 1.0)}, {"y", qBound(0.0, y, 1.0)}});
}

bool Renderer::spanValid() const
{
    if (m_span.size() != 6)
        return false;
    const double w = m_span[2].toDouble(), h = m_span[3].toDouble(), cw = m_span[4].toDouble(), ch = m_span[5].toDouble();
    // spanning a single screen is just the screen
    return w > 0 && h > 0 && cw >= w && ch >= h && (cw > w + 0.5 || ch > h + 0.5);
}

QString Renderer::spanArg() const
{
    QStringList parts;
    for (const QVariant &v : m_span)
        parts << QString::number(v.toDouble(), 'f', 2);
    return parts.join(QLatin1Char(','));
}

void Renderer::setSpan(const QVariantList &v)
{
    if (v == m_span)
        return;
    const bool was = spanValid();
    const QString before = was ? spanArg() : QString();
    m_span = v;
    Q_EMIT settingsChanged();
    const QString after = spanValid() ? spanArg() : QString();
    if (before == after || !m_process)
        return;
    if (m_engine == QLatin1String("mpv")) {
        if (spanValid()) {
            sendMpv({"observe_property", 1, "width"});
            sendMpv({"observe_property", 2, "height"});
            applyMpvSpan();
        } else {
            sendMpv({"set_property", "video-crop", ""});
        }
    } else {
        restart();
    }
}

// A spanned video: scaled to cover all the screens together, this screen shows its own part
void Renderer::applyMpvSpan()
{
    if (!spanValid() || m_videoW <= 0 || m_videoH <= 0)
        return;
    const double x = m_span[0].toDouble(), y = m_span[1].toDouble(), w = m_span[2].toDouble(), h = m_span[3].toDouble();
    const double cw = m_span[4].toDouble(), ch = m_span[5].toDouble();
    const double s = std::max(cw / m_videoW, ch / m_videoH);
    const double ox = (m_videoW * s - cw) / 2.0, oy = (m_videoH * s - ch) / 2.0;
    const int cx = qBound(0, (int)std::lround((ox + x) / s), m_videoW - 1);
    const int cy = qBound(0, (int)std::lround((oy + y) / s), m_videoH - 1);
    const int cwid = qBound(1, (int)std::lround(w / s), m_videoW - cx);
    const int chei = qBound(1, (int)std::lround(h / s), m_videoH - cy);
    sendMpv({"set_property", "video-crop", QStringLiteral("%1x%2+%3+%4").arg(cwid).arg(chei).arg(cx).arg(cy)});
}
