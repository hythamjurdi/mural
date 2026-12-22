// SPDX-License-Identifier: GPL-3.0-only
// Mural's linux-dmabuf client buffer integration for its wallpaper compositor ("mural-linux-dmabuf"):
// Qt's linux-dmabuf plugin plus version 4 (dma-buf feedback). See linuxdmabuf.h.
#include <QtWaylandCompositor/private/qwlclientbufferintegrationfactory_p.h>
#include <QtWaylandCompositor/private/qwlclientbufferintegrationplugin_p.h>
#include "linuxdmabufclientbufferintegration.h"

QT_BEGIN_NAMESPACE

class MuralDmabufClientBufferIntegrationPlugin : public QtWayland::ClientBufferIntegrationPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QtWaylandClientBufferIntegrationFactoryInterface_iid FILE "mural-linux-dmabuf.json")
public:
    QtWayland::ClientBufferIntegration *create(const QString &key, const QStringList &paramList) override
    {
        Q_UNUSED(key);
        Q_UNUSED(paramList);
        return new LinuxDmabufClientBufferIntegration();
    }
};

QT_END_NAMESPACE

#include "main.moc"
