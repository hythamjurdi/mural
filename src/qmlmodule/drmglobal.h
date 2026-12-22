#pragma once
#include <QString>
#include <QVariantMap>

class QWaylandCompositor;

// Advertises the GPU's DRM render node to wallpaper clients through the `wl_drm` protocol.
//
// Why: Qt's compositor only offers linux-dmabuf v3, which has no way to tell clients which GPU
// the compositor runs on. NVIDIA's EGL client library (egl-wayland) refuses to drive a display
// whose GPU it can't identify, so wallpapers silently fell back to Mesa's CPU renderer
// (llvmpipe) — huge CPU use and broken animation. Announcing the render node fixes that.
namespace DrmGlobal {
struct Gpu {
    QString renderNode; // /dev/dri/renderD128
    QString driver;     // nvidia, amdgpu, i915, ...
    bool bootVga = false;
};

// buffer integration the compositor was created with (for muralctl diag)
void setActiveIntegration(const QString &integration);
QString activeIntegration();

Gpu detect();                                    // the GPU driving the desktop (override in mural.conf)
bool install(QWaylandCompositor *compositor);    // adds the wl_drm global (once per compositor)
QVariantMap info();                              // for diagnostics / the Advanced page
}
