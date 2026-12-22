// SPDX-License-Identifier: GPL-3.0-only
// Mural: lets the forked dmabuf plugin build against Qt 6.4 too (6.5 added the texture orphanage)
#pragma once
#include <QtCore/qglobal.h>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QtWaylandCompositor/private/qwltextureorphanage_p.h>
#else
#include <QtGui/QOpenGLContext>
#include <QtOpenGL/QOpenGLTexture>
QT_BEGIN_NAMESPACE
namespace QtWayland {
class QWaylandTextureOrphanage
{
public:
    static QWaylandTextureOrphanage *instance() { static QWaylandTextureOrphanage o; return &o; }
    void admitTexture(QOpenGLTexture *texture, QOpenGLContext *context)
    {
        if (QOpenGLContext::currentContext() == context)
            delete texture; // otherwise leaked, as Qt 6.4's own plugin effectively did
    }
    void deleteTextures() {}
};
}
QT_END_NAMESPACE
#endif
