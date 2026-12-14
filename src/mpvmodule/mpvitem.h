#pragma once
#include <QQmlEngine>
#include <QQuickFramebufferObject>

struct mpv_handle;
struct mpv_render_context;

// In-process video fallback (Advanced → Rendering mode → "In-process"). Uses libmpv's render
// API directly inside plasmashell: zero-copy and very cheap, but no crash isolation.
class MpvItem : public QQuickFramebufferObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    Q_PROPERTY(bool audioEnabled MEMBER m_audioEnabled NOTIFY optionsChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY optionsChanged)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY optionsChanged)
    Q_PROPERTY(double speed READ speed WRITE setSpeed NOTIFY optionsChanged)
    Q_PROPERTY(int scaling READ scaling WRITE setScaling NOTIFY optionsChanged)
    Q_PROPERTY(QString hwdec MEMBER m_hwdec NOTIFY optionsChanged)

public:
    explicit MpvItem(QQuickItem *parent = nullptr);
    ~MpvItem() override;
    Renderer *createRenderer() const override;

    QString source() const { return m_source; }
    void setSource(const QString &s);
    bool paused() const { return m_paused; }
    void setPaused(bool p);
    bool muted() const { return m_muted; }
    void setMuted(bool m);
    int volume() const { return m_volume; }
    void setVolume(int v);
    double speed() const { return m_speed; }
    void setSpeed(double s);
    int scaling() const { return m_scaling; }
    void setScaling(int s);

    mpv_handle *handle() const { return m_mpv; }

Q_SIGNALS:
    void sourceChanged();
    void pausedChanged();
    void optionsChanged();
    void frameReady();

private:
    void ensureMpv();
    void setProp(const char *name, const QVariant &v);
    void command(const QStringList &args);

    mpv_handle *m_mpv = nullptr;
    QString m_source, m_hwdec = QStringLiteral("auto-safe");
    bool m_paused = false, m_audioEnabled = false, m_muted = true;
    int m_volume = 50, m_scaling = 0;
    double m_speed = 1.0;
};
