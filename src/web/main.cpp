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
#include <QJsonArray>
#include <QMouseEvent>
#include <cstdio>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include "mediawatcher.h"
#include <QQuickWindow>
#include <QImage>
#include <QBuffer>
#include <QQmlContext>
#include <QRegularExpression>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTimer>
#include <QElapsedTimer>
#include <QUrl>
#include <QtWebEngineQuick>
#include <QMimeDatabase>
#include <QQuickWebEngineProfile>
#include <QWebEngineUrlRequestJob>
#include <QWebEngineUrlScheme>
#include <QWebEngineUrlSchemeHandler>

#include <cmath>
#include <memory>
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
// Mural: serves one wallpaper's folder as mural-wp://<name>/..., so a web wallpaper reads its
// own files and nothing else on the computer (file:// pages with file access could read any
// file the user can, ~/.ssh included, and send it anywhere). Each wallpaper also gets its own
// origin, so its saved settings (localStorage) aren't readable by other wallpapers.
static const QByteArray kScheme = "mural-wp";

class FolderScheme : public QWebEngineUrlSchemeHandler
{
public:
    explicit FolderScheme(const QString &root, QObject *parent)
        : QWebEngineUrlSchemeHandler(parent)
        , m_root(root)
    {
    }

    void requestStarted(QWebEngineUrlRequestJob *job) override
    {
        if (job->requestMethod() != "GET" && job->requestMethod() != "HEAD") {
            job->fail(QWebEngineUrlRequestJob::RequestDenied);
            return;
        }
        const QString rel = job->requestUrl().path(QUrl::FullyDecoded);
        const QString abs = QFileInfo(m_root + QLatin1Char('/') + rel).canonicalFilePath();
        if (abs.isEmpty() || !abs.startsWith(m_root + QLatin1Char('/')) || !QFileInfo(abs).isFile()) {
            job->fail(QWebEngineUrlRequestJob::UrlNotFound);
            return;
        }
        auto *f = new QFile(abs, job);
        if (!f->open(QIODevice::ReadOnly)) {
            job->fail(QWebEngineUrlRequestJob::RequestDenied);
            return;
        }
        const QString mime = m_mime.mimeTypeForFile(abs, QMimeDatabase::MatchExtension).name();
        job->reply(mime.toUtf8(), f);
    }

private:
    QString m_root;
    QMimeDatabase m_mime;
};

// ------------------------------------------------------------------------------------
class Controller : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QUrl url MEMBER url CONSTANT)
    Q_PROPERTY(int fps MEMBER fps CONSTANT)
    Q_PROPERTY(double renderScale MEMBER renderScale CONSTANT) // <1: page drawn smaller, scaled up
    Q_PROPERTY(int width MEMBER width CONSTANT)
    Q_PROPERTY(int height MEMBER height CONSTANT)
    Q_PROPERTY(bool muted MEMBER muted NOTIFY audioChanged)
    Q_PROPERTY(int volume MEMBER volume NOTIFY audioChanged)
    Q_PROPERTY(bool paused MEMBER paused NOTIFY pausedChanged)
    Q_PROPERTY(bool audioReactive MEMBER audioReactive CONSTANT)
    Q_PROPERTY(QVariantList span MEMBER span CONSTANT) // x, y, w, h, canvasW, canvasH; empty = whole page
    Q_PROPERTY(QString shim READ shim CONSTANT)
    Q_PROPERTY(bool fileAccess MEMBER fileAccess CONSTANT)
    Q_PROPERTY(bool consoleLog MEMBER consoleLog CONSTANT) // MURAL_WEB_CONSOLE=1: page console to stderr

public:
    QUrl url;
    int fps = 30, width = 1920, height = 1080, volume = 50;
    double renderScale = 1.0;
    bool muted = true, paused = false, audioReactive = true;
    QVariantMap defaults, user;
    QVariantList span;
    bool fileAccess = false;
    QString entryFile;             // the wallpaper's index.html on disk
    bool consoleLog = qEnvironmentVariableIntValue("MURAL_WEB_CONSOLE") == 1;       // MURAL_WEB_FILE_ACCESS=1: the old file:// way
    QString schemeRoot;            // the wallpaper's folder, served as mural-wp://

    // Called by the page's profile before the page loads.
    Q_INVOKABLE void installScheme(QObject *profile)
    {
        auto *p = qobject_cast<QQuickWebEngineProfile *>(profile);
        if (!p || schemeRoot.isEmpty())
            return;
        if (!p->urlSchemeHandler(kScheme))
            p->installUrlSchemeHandler(kScheme, new FolderScheme(schemeRoot, this));
    }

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
  // Media integration (what the desktop's players are playing): Mural starts watching the
  // players when a page registers a listener; the last value of each kind is replayed to a
  // listener registered later.
  window.wallpaperMediaIntegration = { PLAYBACK_STOPPED: 0, PLAYBACK_PLAYING: 1, PLAYBACK_PAUSED: 2 };
  var media = {}, mediaLast = {}, mediaAsked = false;
  ["Status", "Properties", "Thumbnail", "Playback", "Timeline"].forEach(function (k) {
    window["wallpaperRegisterMedia" + k + "Listener"] = function (cb) {
      media[k] = cb;
      if (!mediaAsked) { mediaAsked = true; console.log("__MURAL_MEDIA__"); }
      if (mediaLast[k]) { try { cb(mediaLast[k]); } catch (e) {} }
    };
  });
  window.__muralMedia = function (k, ev) {
    mediaLast[k] = ev;
    if (media[k]) { try { media[k](ev); } catch (e) {} }
  };
  window.wallpaperRequestRandomFileForProperty = function (name, cb) {};

  // fetch() of the wallpaper's own files (mural-wp://): done through XMLHttpRequest, which every
  // Qt version serves from a custom scheme (fetch only from Qt 6.6, and not in every case)
  var nativeFetch = window.fetch;
  if (nativeFetch && location.protocol === "mural-wp:") {
    window.fetch = function (input, init) {
      var url;
      try { url = new URL(input && input.url ? input.url : String(input), document.baseURI); } catch (e) { return nativeFetch.apply(this, arguments); }
      if (url.protocol !== "mural-wp:") return nativeFetch.apply(this, arguments);
      var method = (init && init.method) || (input && input.method) || "GET";
      var signal = (init && init.signal) || (input && input.signal);
      return new Promise(function (resolve, reject) {
        var x = new XMLHttpRequest();
        x.open(method, url.href);
        x.responseType = "arraybuffer";
        x.onload = function () {
          var status = x.status || 200;
          var headers = {};
          var type = x.getResponseHeader("Content-Type");
          if (type) headers["Content-Type"] = type;
          try {
            var r = new Response(status === 204 ? null : x.response, { status: status, statusText: x.statusText || "OK", headers: headers });
            try { Object.defineProperty(r, "url", { value: url.href }); } catch (e) {}
            resolve(r);
          } catch (e) { reject(e); }
        };
        x.onerror = function () { reject(new TypeError("Failed to fetch")); };
        if (signal) {
          if (signal.aborted) { reject(new DOMException("The operation was aborted.", "AbortError")); return; }
          signal.addEventListener("abort", function () { x.abort(); reject(new DOMException("The operation was aborted.", "AbortError")); });
        }
        x.send(init && init.body !== undefined ? init.body : null);
      });
    };
  }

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
        const QString dir = QFileInfo(entryFile.isEmpty() ? url.toLocalFile() : entryFile).absolutePath();
        QFile f(dir + "/project.json");
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QJsonObject props = QJsonDocument::fromJson(f.readAll()).object().value("general").toObject().value("properties").toObject();
        for (auto it = props.begin(); it != props.end(); ++it)
            defaults[it.key()] = it.value().toObject().value("value").toVariant();
    }

    // Mural: media integration for the page (MPRIS players), started on the page's request
    Q_INVOKABLE void startMedia()
    {
        if (m_media)
            return;
        m_timelineTimer.setInterval(250);
        connect(&m_timelineTimer, &QTimer::timeout, this, &Controller::sendTimeline);
        m_media = new MediaWatcher(256, this);
        connect(m_media, &MediaWatcher::mediaChanged, this, &Controller::onMedia);
        connect(m_media, &MediaWatcher::artChanged, this, &Controller::onArt);
        sendMedia(QStringLiteral("Status"), QJsonObject{{QStringLiteral("enabled"), true}});
        onArt(QImage()); // until the first cover arrives
    }

    void handle(const QJsonObject &msg)
    {
        const QString cmd = msg.value("cmd").toString();
        if (cmd == QLatin1String("pointer") || cmd == QLatin1String("click") || cmd == QLatin1String("down") || cmd == QLatin1String("up")) {
            const int kind = cmd == QLatin1String("click") ? 1 : cmd == QLatin1String("down") ? 2 : cmd == QLatin1String("up") ? 3 : 0;
            Q_EMIT mouse(kind, msg.value("x").toDouble(0.5), msg.value("y").toDouble(0.5));
            return;
        }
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

Q_SIGNALS:
    void mediaScript(const QString &js);
    void mouse(int kind, double x, double y); // 0 move, 1 click, 2 button down, 3 button up

private:
    AudioSpectrum m_audio;
    MediaWatcher *m_media = nullptr;
    double m_pos = 0, m_duration = 0, m_rate = 1.0;
    bool m_posPlaying = false;
    QElapsedTimer m_posClock;
    QTimer m_timelineTimer;
    QHash<QString, QString> m_mediaSent;
    QJsonObject m_colors;
    bool m_thumbQueued = false;
    QString m_thumb = QStringLiteral("data:image/png;base64,");

    static QString hex(const QJsonValue &v)
    {
        const QStringList c = v.toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (c.size() < 3)
            return QStringLiteral("#000000");
        QString out = QStringLiteral("#");
        for (int i = 0; i < 3; i++)
            out += QStringLiteral("%1").arg(qBound(0, int(std::lround(c[i].toDouble() * 255)), 255), 2, 16, QLatin1Char('0'));
        return out;
    }

    void sendMedia(const QString &kind, const QJsonObject &ev)
    {
        const QString payload = QString::fromUtf8(QJsonDocument(ev).toJson(QJsonDocument::Compact));
        if (m_mediaSent.value(kind) == payload)
            return;
        m_mediaSent.insert(kind, payload);
        Q_EMIT mediaScript(QStringLiteral("window.__muralMedia && window.__muralMedia('%1', %2)").arg(kind, payload));
    }

    void sendThumbnail()
    {
        const bool has = m_thumb.size() > 22;
        QJsonObject ev{{QStringLiteral("thumbnail"), m_thumb}};
        for (const char *k : {"primaryColor", "secondaryColor", "tertiaryColor", "textColor", "highContrastColor"})
            ev.insert(QLatin1String(k), has ? hex(m_colors.value(QLatin1String(k))) : QStringLiteral("#000000"));
        sendMedia(QStringLiteral("Thumbnail"), ev);
    }

    void onMedia(const QString &json)
    {
        const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
        const QString state = o.value(QStringLiteral("state")).toString();
        const bool any = state != QLatin1String("stopped");
        QStringList genres;
        for (const auto &g : o.value(QStringLiteral("genres")).toArray())
            genres << g.toString();
        sendMedia(QStringLiteral("Properties"), QJsonObject{
            {QStringLiteral("title"), o.value(QStringLiteral("title")).toString()},
            {QStringLiteral("artist"), o.value(QStringLiteral("artist")).toString()},
            {QStringLiteral("subTitle"), QString()},
            {QStringLiteral("albumTitle"), o.value(QStringLiteral("album")).toString()},
            {QStringLiteral("albumArtist"), o.value(QStringLiteral("albumArtist")).toString()},
            {QStringLiteral("genres"), genres.join(QStringLiteral(", "))},
            {QStringLiteral("contentType"), any ? QStringLiteral("music") : QString()}});
        sendMedia(QStringLiteral("Playback"), QJsonObject{
            {QStringLiteral("state"), state == QLatin1String("playing") ? 1 : state == QLatin1String("paused") ? 2 : 0}});
        // Timeline: exact (not whole seconds) and, while playing, moved forward 4 times a second
        // from the last reading (players don't announce position changes, and the reading is
        // only taken once a second), so lyrics pages stay in step with the song
        m_pos = o.value(QStringLiteral("position")).toDouble();
        m_duration = o.value(QStringLiteral("duration")).toDouble();
        m_rate = o.value(QStringLiteral("rate")).toDouble(1.0);
        m_posClock.start();
        m_posPlaying = state == QLatin1String("playing");
        sendTimeline();
        if (m_posPlaying && !m_timelineTimer.isActive())
            m_timelineTimer.start();
        else if (!m_posPlaying)
            m_timelineTimer.stop();
        const QJsonObject colors = o.value(QStringLiteral("thumbnail")).toObject();
        if (!colors.isEmpty() && colors != m_colors) {
            m_colors = colors;
            thumbnailSoon();
        }
        if (!any && m_thumb.size() > 22) // nothing plays: no cover
            onArt(QImage());
    }

    void sendTimeline()
    {
        double pos = m_pos;
        if (m_posPlaying && m_posClock.isValid())
            pos += m_posClock.elapsed() / 1000.0 * (m_rate > 0 ? m_rate : 1.0);
        if (m_duration > 0)
            pos = std::min(pos, m_duration);
        sendMedia(QStringLiteral("Timeline"), QJsonObject{
            {QStringLiteral("position"), std::round(pos * 1000) / 1000},
            {QStringLiteral("duration"), std::round(m_duration * 1000) / 1000}});
    }

    void onArt(const QImage &art)
    {
        QString t = QStringLiteral("data:image/png;base64,");
        if (!art.isNull()) {
            QByteArray png;
            QBuffer b(&png);
            b.open(QIODevice::WriteOnly);
            art.save(&b, "PNG");
            t += QString::fromLatin1(png.toBase64());
        }
        m_thumb = t;
        thumbnailSoon();
    }

    // the cover and its colours arrive one right after the other: send them together
    void thumbnailSoon()
    {
        if (m_thumbQueued)
            return;
        m_thumbQueued = true;
        QTimer::singleShot(0, this, [this] {
            m_thumbQueued = false;
            sendThumbnail();
        });
    }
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

// Memory: glibc keeps memory freed by Chromium's threads (texture uploads, image decodes) in
// 64 MB per-thread pools and rarely gives it back, so a page that loads big pictures stays
// hundreds of MB larger than it needs. Large blocks get their own mapping (returned on free)
// and the pools are trimmed now and then. Children (the page's process) get the same through
// GLIBC_TUNABLES. Measured: a page with sixteen 2048x2048 textures 1047 -> 857 MB, same CPU.
static void leanMalloc()
{
#if defined(__GLIBC__)
    if (qEnvironmentVariableIntValue("MURAL_WEB_DEFAULT_MALLOC") == 1)
        return;
    mallopt(M_MMAP_THRESHOLD, 1 << 20);
    mallopt(M_TRIM_THRESHOLD, 4 << 20);
    QByteArray t = qgetenv("GLIBC_TUNABLES");
    if (!t.contains("malloc.mmap_threshold")) {
        if (!t.isEmpty())
            t += ':';
        t += "glibc.malloc.mmap_threshold=1048576:glibc.malloc.trim_threshold=4194304";
        qputenv("GLIBC_TUNABLES", t);
    }
#endif
}

int main(int argc, char *argv[])
{
    leanMalloc();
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
    // No input method: wallpapers never take typing, and on some compositors Qt's Wayland
    // input method crashes the moment a click focuses something in the page.
    if (qEnvironmentVariableIsEmpty("MURAL_WEB_KEEP_IM"))
        qputenv("QT_IM_MODULE", "none");
    if (software)
        qputenv("QT_QUICK_BACKEND", "software");
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "wayland");

    {
        QWebEngineUrlScheme s(kScheme);
        s.setSyntax(QWebEngineUrlScheme::Syntax::Host);
        QWebEngineUrlScheme::Flags fl = QWebEngineUrlScheme::SecureScheme | QWebEngineUrlScheme::CorsEnabled;
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        fl |= QWebEngineUrlScheme::FetchApiAllowed;
#endif
        s.setFlags(fl);
        QWebEngineUrlScheme::registerScheme(s);
    }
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
        {"render-scale", "Draw the page at this fraction of the window size and scale it up (0.25-1)", "scale", "1"},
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
    ctl.fileAccess = qEnvironmentVariableIntValue("MURAL_WEB_FILE_ACCESS") == 1;
    if (ctl.url.isLocalFile())
        ctl.entryFile = ctl.url.toLocalFile();
    if (ctl.url.isLocalFile() && !ctl.fileAccess) {
        const QFileInfo entry(ctl.url.toLocalFile());
        ctl.schemeRoot = entry.dir().canonicalPath();
        QString host = entry.dir().dirName().toLower();
        host.remove(QRegularExpression(QStringLiteral("[^a-z0-9]")));
        host = QStringLiteral("w") + host.left(60);
        QUrl u;
        u.setScheme(QString::fromLatin1(kScheme));
        u.setHost(host);
        u.setPath(QLatin1Char('/') + entry.fileName());
        u.setQuery(ctl.url.query());
        u.setFragment(ctl.url.fragment());
        ctl.url = u;
    }
    ctl.width = p.value("width").toInt();
    ctl.height = p.value("height").toInt();
    ctl.fps = p.value("fps").toInt();
    ctl.renderScale = qBound(0.25, p.value("render-scale").toDouble(), 1.0);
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
    // Mural: the desktop's mouse (sent by the plugin when "react to the mouse" is on) as real
    // mouse events, so pages get hover, mousemove and clicks
    if (auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
        auto held = std::make_shared<bool>(false);
        auto logged = std::make_shared<int>(0);
        QObject::connect(&ctl, &Controller::mouse, win, [win, held, logged](int kind, double x, double y) {
            // the first few button events go to Mural's log (muralctl diag): shows whether clicks arrive
            if (kind != 0 && *logged < 12) {
                ++*logged;
                fprintf(stderr, "mouse: %s at %.3f,%.3f\n", kind == 1 ? "click" : kind == 2 ? "down" : "up", x, y);
                fflush(stderr);
            }
            const QPointF pos(x * win->width(), y * win->height());
            const QPointF global = win->mapToGlobal(pos);
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, global, b, bs, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &e);
            };
            const Qt::MouseButtons now = *held ? Qt::LeftButton : Qt::NoButton;
            send(QEvent::MouseMove, Qt::NoButton, now);
            if ((kind == 1 || kind == 2) && !*held) {
                send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
                *held = true;
            }
            if ((kind == 1 || kind == 3) && *held) {
                send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
                *held = false;
            }
        });
    }
#if defined(__GLIBC__)
    // hand freed memory back to the system: shortly after the page has loaded, then every minute
    QTimer trimTimer;
    QObject::connect(&trimTimer, &QTimer::timeout, [&trimTimer] {
        malloc_trim(0);
        trimTimer.setInterval(60 * 1000);
    });
    if (qEnvironmentVariableIntValue("MURAL_WEB_DEFAULT_MALLOC") != 1)
        trimTimer.start(20 * 1000);
#endif
    return app.exec();
}

#include "main.moc"
