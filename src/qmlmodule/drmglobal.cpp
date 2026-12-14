#include "drmglobal.h"
#include "muralconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QWaylandCompositor>

#include <unistd.h>
#include <wayland-server.h>
#include "wayland-drm-server-protocol.h"

namespace {

struct DrmState {
    QByteArray node;
};
DrmState g_state;
QSet<QWaylandCompositor *> g_installed;
QString g_lastResult = QStringLiteral("not attempted");

// ---- protocol handlers: we only advertise the device; buffers come through linux-dmabuf ----
void drmAuthenticate(wl_client *, wl_resource *resource, uint32_t)
{
    wl_drm_send_authenticated(resource);
}

void drmCreateBuffer(wl_client *, wl_resource *resource, uint32_t, uint32_t, int32_t, int32_t, uint32_t, uint32_t)
{
    wl_resource_post_error(resource, WL_DRM_ERROR_INVALID_NAME, "flink buffers are not supported; use linux-dmabuf");
}

void drmCreatePlanarBuffer(wl_client *, wl_resource *resource, uint32_t, uint32_t, int32_t, int32_t, uint32_t, int32_t,
                           int32_t, int32_t, int32_t, int32_t, int32_t)
{
    wl_resource_post_error(resource, WL_DRM_ERROR_INVALID_NAME, "flink buffers are not supported; use linux-dmabuf");
}

void drmCreatePrimeBuffer(wl_client *, wl_resource *resource, uint32_t, int32_t fd, int32_t, int32_t, uint32_t, int32_t,
                          int32_t, int32_t, int32_t, int32_t, int32_t)
{
    ::close(fd);
    wl_resource_post_error(resource, WL_DRM_ERROR_INVALID_NAME, "prime buffers over wl_drm are not supported; use linux-dmabuf");
}

const struct wl_drm_interface kDrmImpl = {
    drmAuthenticate,
    drmCreateBuffer,
    drmCreatePlanarBuffer,
    drmCreatePrimeBuffer,
};

void bindDrm(wl_client *client, void *, uint32_t version, uint32_t id)
{
    wl_resource *res = wl_resource_create(client, &wl_drm_interface, int(qMin<uint32_t>(version, 2)), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(res, &kDrmImpl, nullptr, nullptr);
    wl_drm_send_device(res, g_state.node.constData());
    wl_drm_send_format(res, WL_DRM_FORMAT_ARGB8888);
    wl_drm_send_format(res, WL_DRM_FORMAT_XRGB8888);
    wl_drm_send_format(res, WL_DRM_FORMAT_ABGR8888);
    wl_drm_send_format(res, WL_DRM_FORMAT_XBGR8888);
    if (wl_resource_get_version(res) >= 2)
        wl_drm_send_capabilities(res, 0); // no PRIME over wl_drm: clients must use linux-dmabuf
}

QString readLink(const QString &path)
{
    return QFileInfo(QFileInfo(path).symLinkTarget()).fileName();
}

} // namespace

namespace DrmGlobal {

Gpu detect()
{
    Gpu best;
    const QString override = MuralConfig::instance()->drmRenderNode();
    QDir dri(QStringLiteral("/dev/dri"));
    const QStringList nodes = dri.entryList({QStringLiteral("renderD*")}, QDir::System | QDir::Files, QDir::Name);
    QList<Gpu> gpus;
    for (const QString &n : nodes) {
        Gpu g;
        g.renderNode = dri.absoluteFilePath(n);
        const QString sys = QStringLiteral("/sys/class/drm/%1/device").arg(n);
        g.driver = readLink(sys + "/driver");
        QFile vga(sys + "/boot_vga");
        g.bootVga = vga.open(QIODevice::ReadOnly) && vga.readAll().trimmed() == "1";
        gpus << g;
        if (!override.isEmpty() && g.renderNode == override)
            return g;
    }
    // Prefer the GPU the firmware booted on (the one driving the desktop), then NVIDIA, then any.
    for (const Gpu &g : gpus)
        if (g.bootVga)
            return g;
    for (const Gpu &g : gpus)
        if (g.driver.startsWith(QLatin1String("nvidia")))
            return g;
    return gpus.isEmpty() ? best : gpus.first();
}

bool install(QWaylandCompositor *compositor)
{
    if (!compositor || g_installed.contains(compositor))
        return g_installed.contains(compositor);
    const QString mode = MuralConfig::instance()->advertiseDrm(); // auto | always | never
    if (mode == QLatin1String("never")) {
        g_lastResult = QStringLiteral("disabled in settings");
        return false;
    }
    const Gpu gpu = detect();
    if (gpu.renderNode.isEmpty()) {
        g_lastResult = QStringLiteral("no DRM render node found");
        return false;
    }
    // Mesa drivers usually get wl_drm from Qt's own EGL integration already; NVIDIA never does.
    if (mode != QLatin1String("always") && !gpu.driver.startsWith(QLatin1String("nvidia"))) {
        g_lastResult = QStringLiteral("not needed for %1").arg(gpu.driver);
        return false;
    }
    wl_display *display = compositor->display();
    if (!display) {
        g_lastResult = QStringLiteral("compositor not created yet");
        return false;
    }
    g_state.node = gpu.renderNode.toUtf8();
    if (!wl_global_create(display, &wl_drm_interface, 2, nullptr, bindDrm)) {
        g_lastResult = QStringLiteral("wl_global_create failed");
        return false;
    }
    g_installed.insert(compositor);
    QObject::connect(compositor, &QObject::destroyed, [compositor] { g_installed.remove(compositor); });
    g_lastResult = QStringLiteral("advertising %1 (%2)").arg(gpu.renderNode, gpu.driver);
    return true;
}

QVariantMap info()
{
    const Gpu g = detect();
    return {{"renderNode", g.renderNode}, {"driver", g.driver}, {"bootVga", g.bootVga}, {"wlDrm", g_lastResult}};
}

} // namespace DrmGlobal
