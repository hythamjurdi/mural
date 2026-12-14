#include "mpvitem.h"

#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QQuickWindow>

#include <clocale>
#include <mpv/client.h>
#include <mpv/render_gl.h>

namespace {
void *getProcAddress(void *, const char *name)
{
    QOpenGLContext *ctx = QOpenGLContext::currentContext();
    return ctx ? reinterpret_cast<void *>(ctx->getProcAddress(QByteArray(name))) : nullptr;
}

class MpvRenderer : public QQuickFramebufferObject::Renderer
{
public:
    explicit MpvRenderer(MpvItem *item)
        : m_item(item)
    {
    }
    ~MpvRenderer() override
    {
        if (m_ctx)
            mpv_render_context_free(m_ctx);
    }

    QOpenGLFramebufferObject *createFramebufferObject(const QSize &size) override
    {
        if (!m_ctx && m_item->handle()) {
            mpv_opengl_init_params gl{getProcAddress, nullptr};
            int advanced = 1;
            mpv_render_param params[] = {
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
                {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl},
                {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced},
                {MPV_RENDER_PARAM_INVALID, nullptr},
            };
            if (mpv_render_context_create(&m_ctx, m_item->handle(), params) >= 0) {
                mpv_render_context_set_update_callback(
                    m_ctx,
                    [](void *ctx) { QMetaObject::invokeMethod(static_cast<MpvItem *>(ctx), "update", Qt::QueuedConnection); },
                    m_item);
            }
        }
        return QQuickFramebufferObject::Renderer::createFramebufferObject(size);
    }

    void render() override
    {
        if (!m_ctx)
            return;
        QOpenGLFramebufferObject *fbo = framebufferObject();
        mpv_opengl_fbo mfbo{int(fbo->handle()), fbo->width(), fbo->height(), 0};
        int flip = 0;
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_OPENGL_FBO, &mfbo},
            {MPV_RENDER_PARAM_FLIP_Y, &flip},
            {MPV_RENDER_PARAM_INVALID, nullptr},
        };
        mpv_render_context_render(m_ctx, params);
    }

private:
    MpvItem *m_item;
    mpv_render_context *m_ctx = nullptr;
};
} // namespace

MpvItem::MpvItem(QQuickItem *parent)
    : QQuickFramebufferObject(parent)
{
    setMirrorVertically(true);
}

MpvItem::~MpvItem()
{
    if (m_mpv)
        mpv_terminate_destroy(m_mpv);
}

void MpvItem::ensureMpv()
{
    if (m_mpv)
        return;
    std::setlocale(LC_NUMERIC, "C"); // libmpv requirement
    m_mpv = mpv_create();
    if (!m_mpv)
        return;
    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "config", "no");
    mpv_set_option_string(m_mpv, "loop-file", "inf");
    mpv_set_option_string(m_mpv, "cache", "no");
    mpv_set_option_string(m_mpv, "demuxer-max-bytes", "8MiB");
    mpv_set_option_string(m_mpv, "demuxer-max-back-bytes", "0");
    mpv_set_option_string(m_mpv, "hwdec", m_hwdec.toUtf8().constData());
    mpv_set_option_string(m_mpv, "audio-client-name", "mural");
    if (!m_audioEnabled)
        mpv_set_option_string(m_mpv, "aid", "no");
    mpv_initialize(m_mpv);
    setScaling(m_scaling);
}

QQuickFramebufferObject::Renderer *MpvItem::createRenderer() const
{
    const_cast<MpvItem *>(this)->ensureMpv();
    return new MpvRenderer(const_cast<MpvItem *>(this));
}

void MpvItem::setProp(const char *name, const QVariant &v)
{
    if (!m_mpv)
        return;
    const QByteArray s = v.typeId() == QMetaType::Bool ? QByteArray(v.toBool() ? "yes" : "no") : v.toString().toUtf8();
    mpv_set_property_string(m_mpv, name, s.constData());
}

void MpvItem::command(const QStringList &args)
{
    if (!m_mpv)
        return;
    QList<QByteArray> bytes;
    QVector<const char *> argv;
    for (const QString &a : args)
        bytes << a.toUtf8();
    for (const QByteArray &b : bytes)
        argv << b.constData();
    argv << nullptr;
    mpv_command_async(m_mpv, 0, argv.data());
}

void MpvItem::setSource(const QString &s)
{
    if (m_source == s)
        return;
    m_source = s;
    ensureMpv();
    command({"loadfile", s});
    Q_EMIT sourceChanged();
}

void MpvItem::setPaused(bool p)
{
    if (m_paused == p)
        return;
    m_paused = p;
    setProp("pause", p);
    Q_EMIT pausedChanged();
}

void MpvItem::setMuted(bool m)
{
    m_muted = m;
    setProp("mute", m);
    Q_EMIT optionsChanged();
}

void MpvItem::setVolume(int v)
{
    m_volume = v;
    setProp("volume", v);
    Q_EMIT optionsChanged();
}

void MpvItem::setSpeed(double s)
{
    m_speed = s;
    setProp("speed", s);
    Q_EMIT optionsChanged();
}

void MpvItem::setScaling(int s)
{
    m_scaling = s;
    setProp("keepaspect", s != 2);
    setProp("panscan", s == 0 ? 1.0 : 0.0);
    Q_EMIT optionsChanged();
}
