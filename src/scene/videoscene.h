// SPDX-License-Identifier: GPL-2.0-or-later
// mural-scene --video: plays a video wallpaper through the scene renderer. A one-layer scene is
// written around the file (canvas = the video's size), whose texture "$muralvideo" the renderer
// decodes on the GPU (Vulkan Video) into NV12 and the layer's shader turns into RGB. Much
// lighter than a separate mpv: no OpenGL video output, no CUDA, no player scripts.
#pragma once

#include <QString>

struct VideoInfo {
    int width = 0;
    int height = 0;
    double fps = 0;
    bool bt709 = true;
    bool fullRange = false;
    QString error;
};

// Reads the first video stream's size, frame rate and colour standard.
VideoInfo probeVideo(const QString &file);

// Writes scene.json, the layer's model/material and shaders into `dir`, and links `dir/video` to
// the file. Returns an error message, or an empty string.
QString writeVideoScene(const QString &dir, const QString &file, const VideoInfo &info);
