// mural-web: runs one Wallpaper Engine *web* wallpaper in its own process.
// It is a plain Wayland client of the screen's private Mural compositor. Control messages
// (pause, properties, audio) arrive as JSON lines on stdin from the plugin.

#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QtWebEngineQuick>

#include <cmath>
#include <complex>
#include <unistd.h>
#include <vector>

// ------------------------------------------------------------------------------------
// Audio capture (for "audio responsive" wallpapers): reads the default output's monitor via
// `parec` and turns it into Wallpaper Engine's 128-value spectrum (64 left + 64 right).
class AudioSpectrum : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    void start()
    {
        if (m_proc)
            return;
        const QString parec = QStandardPaths::findExecutable(QStringLiteral("parec"));
        if (parec.isEmpty())
            return;
        m_proc = new QProcess(this);
        connect(m_proc, &QProcess::readyReadStandardOutput, this, [this] { m_buffer.append(m_proc->readAllStandardOutput()); });
        // MURAL_AUDIO_DEVICE: a capture source picked in Mural's settings
        QString device = qEnvironmentVariable("MURAL_AUDIO_DEVICE");
        if (device.isEmpty())
            device = QStringLiteral("@DEFAULT_MONITOR@");
        m_proc->start(parec, {"--raw", "--format=float32le", "--rate=44100", "--channels=2", "--latency-msec=30",
                              "--device=" + device, "--client-name=mural-audio", "--stream-name=mural-audio"});
        m_timer.setInterval(33);
        connect(&m_timer, &QTimer::timeout, this, &AudioSpectrum::compute);
        m_timer.start();
        m_smooth.assign(128, 0.0f);
    }
    void stop()
    {
        m_timer.stop();
        if (m_proc) {
            m_proc->kill();
            m_proc->deleteLater();
            m_proc = nullptr;
        }
    }
Q_SIGNALS:
    void frame(const QVariantList &values);

private:
    static void fft(std::vector<std::complex<float>> &a)
    {
        const size_t n = a.size();
        for (size_t i = 1, j = 0; i < n; ++i) {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
                std::swap(a[i], a[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1) {
            const float ang = -2.0f * float(M_PI) / float(len);
            const std::complex<float> wl(std::cos(ang), std::sin(ang));
            for (size_t i = 0; i < n; i += len) {
                std::complex<float> w(1);
                for (size_t j = 0; j < len / 2; ++j) {
                    const auto u = a[i + j], v = a[i + j + len / 2] * w;
                    a[i + j] = u + v;
                    a[i + j + len / 2] = u - v;
                    w *= wl;
                }
            }
        }
    }
    void compute()
    {
        constexpr int N = 1024;
        constexpr int frameBytes = 2 * sizeof(float);
        if (m_buffer.size() < N * frameBytes) {
            // silence decays smoothly
            for (float &v : m_smooth) v *= 0.8f;
        } else {
            const float *s = reinterpret_cast<const float *>(m_buffer.constData() + m_buffer.size() - N * frameBytes);
            for (int ch = 0; ch < 2; ++ch) {
                std::vector<std::complex<float>> a(N);
                for (int i = 0; i < N; ++i) {
                    const float window = 0.5f - 0.5f * std::cos(2.0f * float(M_PI) * i / (N - 1));
                    a[i] = s[i * 2 + ch] * window;
                }
                fft(a);
                for (int b = 0; b < 64; ++b) {
                    // log-spaced bands across ~40 Hz .. 16 kHz
                    const int lo = int(std::pow(2.0, 1.0 + b * 8.0 / 64.0));
                    const int hi = qMax(lo + 1, int(std::pow(2.0, 1.0 + (b + 1) * 8.0 / 64.0)));
                    float mag = 0;
                    for (int k = lo; k < hi && k < N / 2; ++k)
                        mag = qMax(mag, std::abs(a[k]));
                    float v = std::sqrt(mag / (N / 8.0f));
                    v = qBound(0.0f, v, 1.0f);
                    float &sm = m_smooth[ch * 64 + b];
                    sm = v > sm ? v : sm * 0.75f + v * 0.25f;
                }
            }
            if (m_buffer.size() > N * frameBytes * 4)
                m_buffer.remove(0, m_buffer.size() - N * frameBytes * 2);
        }
        QVariantList out;
        out.reserve(128);
        for (float v : m_smooth)
            out << double(v);
        Q_EMIT frame(out);
    }

    QProcess *m_proc = nullptr;
    QByteArray m_buffer;
    QTimer m_timer;
    std::vector<float> m_smooth;
};

// ------------------------------------------------------------------------------------
class Controller : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QUrl url MEMBER url CONSTANT)
    Q_PROPERTY(int fps MEMBER fps CONSTANT)
    Q_PROPERTY(int width MEMBER width CONSTANT)
    Q_PROPERTY(int height MEMBER height CONSTANT)
    Q_PROPERTY(bool muted MEMBER muted NOTIFY audioChanged)
    Q_PROPERTY(int volume MEMBER volume NOTIFY audioChanged)
    Q_PROPERTY(bool paused MEMBER paused NOTIFY pausedChanged)
    Q_PROPERTY(bool audioReactive MEMBER audioReactive CONSTANT)
    Q_PROPERTY(QVariantList span MEMBER span CONSTANT) // x, y, w, h, canvasW, canvasH; empty = whole page
    Q_PROPERTY(QString shim READ shim CONSTANT)

public:
    QUrl url;
    int fps = 30, width = 1920, height = 1080, volume = 50;
    bool muted = true, paused = false, audioReactive = true;
    QVariantMap defaults, user;
    QVariantList span;

    Q_INVOKABLE QVariantMap allProperties() const
    {
        // Wallpaper Engine passes { key: { value: v } } for every property on load.
        QVariantMap out;
        for (auto it = defaults.cbegin(); it != defaults.cend(); ++it)
            out[it.key()] = QVariantMap{{"value", user.contains(it.key()) ? user.value(it.key()) : it.value()}};
        for (auto it = user.cbegin(); it != user.cend(); ++it)
            if (!out.contains(it.key()))
                out[it.key()] = QVariantMap{{"value", it.value()}};
        return out;
    }

    Q_INVOKABLE void startAudio()
    {
        if (audioReactive)
            m_audio.start();
    }

    QString shim() const
    {
        return QStringLiteral(R"JS(
(function () {
  if (window.__muralShim) return; window.__muralShim = true;
  var FPS = %1;
  var listeners = [];
  window.wallpaperRegisterAudioListener = function (cb) { listeners.push(cb); console.log("__MURAL_AUDIO__"); };
  window.__muralAudio = function (a) { for (var i = 0; i < listeners.length; i++) { try { listeners[i](a); } catch (e) {} } };
  var noop = function () {};
  ["wallpaperRegisterMediaStatusListener", "wallpaperRegisterMediaPropertiesListener",
   "wallpaperRegisterMediaThumbnailListener", "wallpaperRegisterMediaPlaybackListener",
   "wallpaperRegisterMediaTimelineListener"].forEach(function (n) { window[n] = noop; });
  window.wallpaperRequestRandomFileForProperty = function (name, cb) {};

  // FPS cap + pause for requestAnimationFrame-driven wallpapers.
  var raf = window.requestAnimationFrame.bind(window), caf = window.cancelAnimationFrame.bind(window);
  var interval = FPS > 0 ? 1000 / FPS : 0, last = -1e9, nextId = 1, map = new Map(), held = [];
  window.__muralPaused = false;
  window.requestAnimationFrame = function (cb) {
    var id = nextId++;
    var step = function (t) {
      if (!map.has(id)) return;
      if (window.__muralPaused) { map.delete(id); held.push([id, cb]); return; }
      if (t === last || t - last >= interval - 1) { last = t; map.delete(id); cb(t); }
      else map.set(id, raf(step));
    };
    map.set(id, raf(step));
    return id;
  };
  window.cancelAnimationFrame = function (id) {
    var inner = map.get(id); if (inner) caf(inner); map.delete(id);
    held = held.filter(function (h) { return h[0] !== id; });
  };
  var pausedMedia = [];
  window.__muralSetPaused = function (p) {
    window.__muralPaused = p;
    if (p) {
      document.querySelectorAll("video,audio").forEach(function (m) { if (!m.paused) { m.pause(); pausedMedia.push(m); } });
    } else {
      pausedMedia.forEach(function (m) { try { m.play(); } catch (e) {} }); pausedMedia = [];
      var h = held; held = [];
      h.forEach(function (x) { window.requestAnimationFrame(x[1]); });
    }
    var l = window.wallpaperPropertyListener;
    if (l && typeof l.setPaused === "function") { try { l.setPaused(p); } catch (e) {} }
  };
})();
)JS").arg(fps);
    }

Q_SIGNALS:
    void audioChanged();
    void pausedChanged();
    void propsChanged();
    void audioFrame(const QVariantList &values);

public:
    Controller()
    {
        connect(&m_audio, &AudioSpectrum::frame, this, &Controller::audioFrame);
    }

    void loadDefaults()
    {
        const QString dir = QFileInfo(url.toLocalFile()).absolutePath();
        QFile f(dir + "/project.json");
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QJsonObject props = QJsonDocument::fromJson(f.readAll()).object().value("general").toObject().value("properties").toObject();
        for (auto it = props.begin(); it != props.end(); ++it)
            defaults[it.key()] = it.value().toObject().value("value").toVariant();
    }

    void handle(const QJsonObject &msg)
    {
        const QString cmd = msg.value("cmd").toString();
        if (cmd == QLatin1String("pause") || cmd == QLatin1String("resume")) {
            paused = cmd == QLatin1String("pause");
            if (paused)
                m_audio.stop();
            Q_EMIT pausedChanged();
        } else if (cmd == QLatin1String("props")) {
            user = msg.value("props").toObject().toVariantMap();
            Q_EMIT propsChanged();
        } else if (cmd == QLatin1String("audio")) {
            muted = msg.value("muted").toBool(muted);
            volume = msg.value("volume").toInt(volume);
            Q_EMIT audioChanged();
        }
    }

private:
    AudioSpectrum m_audio;
};

static QByteArray chromiumFlags(int mode, bool software)
{
    QByteArrayList f = {
        "--disable-features=BackForwardCache,Translate,MediaRouter,OptimizationHints,SpareRendererForSitePerProcess,AutofillServerCommunication",
        "--disable-extensions", "--disable-breakpad", "--no-first-run", "--disable-background-networking",
        "--disable-sync", "--disable-default-apps", "--autoplay-policy=no-user-gesture-required",
    };
    if (mode >= 1) // lean (default): one renderer, GPU work in the browser process, capped JS heap
        f << "--renderer-process-limit=1" << "--process-per-site" << "--in-process-gpu" << "--disable-site-isolation-trials"
          << "--js-flags=--max-old-space-size=256" << "--num-raster-threads=1" << "--disk-cache-size=33554432";
    if (mode >= 2) // minimal: everything in one process (lowest RAM, least robust)
        f << "--single-process" << "--no-sandbox";
    if (software)
        f << "--disable-gpu" << "--disable-gpu-compositing";
    QByteArray extra = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    if (!extra.isEmpty())
        f << extra;
    return f.join(' ');
}

int main(int argc, char *argv[])
{
    // Chromium flags must be set before anything WebEngine-related starts: peek at argv.
    int mode = 1;
    bool software = false;
    for (int i = 1; i < argc; ++i) {
        const QByteArray a(argv[i]);
        if (a == "--memory-mode" && i + 1 < argc)
            mode = QByteArray(argv[i + 1]).toInt();
        else if (a == "--software")
            software = true;
    }
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", chromiumFlags(mode, software));
    if (software)
        qputenv("QT_QUICK_BACKEND", "software");
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "wayland");

    QtWebEngineQuick::initialize();
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("mural-web"));
    QGuiApplication::setDesktopFileName(QStringLiteral("mural-web"));

    QCommandLineParser p;
    p.addOptions({
        {"url", "Wallpaper entry page", "url"},
        {"width", "Width", "px", "1920"},
        {"height", "Height", "px", "1080"},
        {"fps", "Frame rate cap", "fps", "30"},
        {"memory-mode", "0 normal, 1 lean, 2 minimal", "mode", "1"},
        {"volume", "Volume 0-100", "v", "50"},
        {"muted", "Start muted"},
        {"audio-reactive", "Feed audio spectrum to the wallpaper"},
        {"software", "Software rendering"},
        {"props", "User properties (JSON)", "json"},
        {"span", "Show this part of a page spanning several screens", "x,y,w,h,canvasW,canvasH"},
    });
    p.addHelpOption();
    p.process(app);

    Controller ctl;
    ctl.url = QUrl(p.value("url"));
    ctl.width = p.value("width").toInt();
    ctl.height = p.value("height").toInt();
    ctl.fps = p.value("fps").toInt();
    ctl.volume = p.value("volume").toInt();
    ctl.muted = p.isSet("muted");
    ctl.audioReactive = p.isSet("audio-reactive");
    if (p.isSet("span")) {
        const QStringList v = p.value("span").split(QLatin1Char(','));
        if (v.size() == 6)
            for (const QString &x : v)
                ctl.span << x.toDouble();
    }
    ctl.user = QJsonDocument::fromJson(p.value("props").toUtf8()).object().toVariantMap();
    ctl.loadDefaults();

    // Control channel: JSON lines on stdin. EOF = plugin went away -> quit.
    QSocketNotifier stdinNotifier(STDIN_FILENO, QSocketNotifier::Read);
    QByteArray pending;
    QObject::connect(&stdinNotifier, &QSocketNotifier::activated, &app, [&] {
        char buf[4096];
        const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
        if (n <= 0) {
            app.quit();
            return;
        }
        pending.append(buf, int(n));
        int nl;
        while ((nl = pending.indexOf('\n')) >= 0) {
            const QByteArray line = pending.left(nl);
            pending.remove(0, nl + 1);
            const QJsonDocument doc = QJsonDocument::fromJson(line);
            if (doc.isObject())
                ctl.handle(doc.object());
        }
    });

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("ctl"), &ctl);
    engine.load(QUrl(QStringLiteral("qrc:/mural-web/main.qml")));
    if (engine.rootObjects().isEmpty())
        return 2;
    return app.exec();
}

#include "main.moc"
