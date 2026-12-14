// SPDX-License-Identifier: GPL-2.0-or-later
#include "videoscene.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

extern "C" {
#include <libavformat/avformat.h>
}

VideoInfo probeVideo(const QString &file)
{
    VideoInfo info;
    AVFormatContext *fmt = nullptr;
    if (avformat_open_input(&fmt, QFile::encodeName(file).constData(), nullptr, nullptr) < 0) {
        info.error = QStringLiteral("cannot open %1").arg(file);
        return info;
    }
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        info.error = QStringLiteral("cannot read %1").arg(file);
        return info;
    }
    const int si = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (si < 0) {
        avformat_close_input(&fmt);
        info.error = QStringLiteral("no video stream in %1").arg(file);
        return info;
    }
    const AVStream *st = fmt->streams[si];
    const AVCodecParameters *cp = st->codecpar;
    info.width = cp->width;
    info.height = cp->height;
    if (st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0)
        info.fps = av_q2d(st->avg_frame_rate);
    else if (st->r_frame_rate.num > 0 && st->r_frame_rate.den > 0)
        info.fps = av_q2d(st->r_frame_rate);
    info.fullRange = cp->color_range == AVCOL_RANGE_JPEG;
    // unspecified: HD and larger is BT.709, as players assume
    info.bt709 = cp->color_space == AVCOL_SPC_BT709
        || (cp->color_space != AVCOL_SPC_BT470BG && cp->color_space != AVCOL_SPC_SMPTE170M && cp->height >= 720);
    avformat_close_input(&fmt);
    if (info.width <= 0 || info.height <= 0 || info.width > 8192 || info.height > 8192)
        info.error = QStringLiteral("unsupported video size %1x%2").arg(info.width).arg(info.height);
    return info;
}

namespace {

const char *kVert = R"(
uniform mat4 g_ModelViewProjectionMatrix;

attribute vec3 a_Position;
attribute vec2 a_TexCoord;

varying vec2 v_TexCoord;

void main() {
	gl_Position = mul(vec4(a_Position, 1.0), g_ModelViewProjectionMatrix);
	v_TexCoord = a_TexCoord;
}
)";

// g_Texture0 holds NV12 in one 8-bit plane: VH luma rows, then the chroma rows (U V U V ...).
// Bilinear filtering by hand (the plane can't be filtered as one image).
const char *kFrag = R"(
uniform sampler2D g_Texture0;

varying vec2 v_TexCoord;

float lumaAt(ivec2 p) {
	p = clamp(p, ivec2(0, 0), ivec2(VW - 1, VH - 1));
	return texelFetch(g_Texture0, p, 0).r;
}

vec2 chromaAt(ivec2 c) {
	c = clamp(c, ivec2(0, 0), ivec2((VW + 1) / 2 - 1, (VH + 1) / 2 - 1));
	return vec2(texelFetch(g_Texture0, ivec2(c.x * 2, VH + c.y), 0).r,
	            texelFetch(g_Texture0, ivec2(c.x * 2 + 1, VH + c.y), 0).r);
}

void main() {
	vec2 p = v_TexCoord * vec2(float(VW), float(VH)) - 0.5;
	ivec2 i = ivec2(floor(p));
	vec2 f = fract(p);
	float y = mix(mix(lumaAt(i), lumaAt(i + ivec2(1, 0)), f.x),
	              mix(lumaAt(i + ivec2(0, 1)), lumaAt(i + ivec2(1, 1)), f.x), f.y);
	vec2 c = v_TexCoord * vec2(float(VW) * 0.5, float(VH) * 0.5) - 0.5;
	ivec2 ci = ivec2(floor(c));
	vec2 cf = fract(c);
	vec2 uv = mix(mix(chromaAt(ci), chromaAt(ci + ivec2(1, 0)), cf.x),
	              mix(chromaAt(ci + ivec2(0, 1)), chromaAt(ci + ivec2(1, 1)), cf.x), cf.y);
#if FULLRANGE
	uv -= 0.5;
#else
	y = (y - 16.0 / 255.0) * (255.0 / 219.0);
	uv = (uv - 128.0 / 255.0) * (255.0 / 224.0);
#endif
#if BT709
	vec3 rgb = vec3(y + 1.5748 * uv.y, y - 0.1873 * uv.x - 0.4681 * uv.y, y + 1.8556 * uv.x);
#else
	vec3 rgb = vec3(y + 1.402 * uv.y, y - 0.344136 * uv.x - 0.714136 * uv.y, y + 1.772 * uv.x);
#endif
	gl_FragColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
)";

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size();
}

} // namespace

QString writeVideoScene(const QString &dir, const QString &file, const VideoInfo &info)
{
    QDir d(dir);
    if (!d.mkpath(QStringLiteral("models")) || !d.mkpath(QStringLiteral("materials")) || !d.mkpath(QStringLiteral("shaders")))
        return QStringLiteral("cannot create %1").arg(dir);
    const int w = info.width, h = info.height;
    const QString wh = QStringLiteral("%1 %2").arg(w).arg(h);
    const QString centre = QStringLiteral("%1 %2 0").arg(w / 2.0).arg(h / 2.0);

    QJsonObject general{
        {"ambientcolor", "0 0 0"}, {"bloom", false}, {"cameraparallax", false}, {"clearcolor", "0 0 0"},
        {"clearenabled", true}, {"farz", 10000.0}, {"fov", 50.0}, {"nearz", 0.01},
        {"orthogonalprojection", QJsonObject{{"width", w}, {"height", h}}}, {"skylightcolor", "0 0 0"}, {"zoom", 1.0},
    };
    QJsonObject layer{
        {"id", 1}, {"name", "video"}, {"image", "models/muralvideo.json"}, {"origin", centre},
        {"angles", "0 0 0"}, {"scale", "1 1 1"}, {"size", wh}, {"visible", true}, {"locktransforms", true},
    };
    QJsonObject scene{
        {"camera", QJsonObject{{"center", centre.left(centre.size() - 1) + "-1"}, {"eye", centre}, {"up", "0 1 0"}}},
        {"general", general},
        {"objects", QJsonArray{layer}},
        {"version", 5},
    };
    QJsonObject pass{
        {"blending", "normal"}, {"cullmode", "nocull"}, {"depthtest", "disabled"}, {"depthwrite", "disabled"},
        {"shader", "mural_video"}, {"textures", QJsonArray{"$muralvideo"}},
        {"combos", QJsonObject{{"VW", w}, {"VH", h}, {"BT709", info.bt709 ? 1 : 0}, {"FULLRANGE", info.fullRange ? 1 : 0}}},
    };
    const bool ok = writeFile(d.filePath("scene.json"), QJsonDocument(scene).toJson())
        && writeFile(d.filePath("models/muralvideo.json"),
                     QJsonDocument(QJsonObject{{"material", "materials/muralvideo.json"}}).toJson())
        && writeFile(d.filePath("materials/muralvideo.json"),
                     QJsonDocument(QJsonObject{{"passes", QJsonArray{pass}}}).toJson())
        && writeFile(d.filePath("shaders/mural_video.vert"), kVert)
        && writeFile(d.filePath("shaders/mural_video.frag"), kFrag);
    if (!ok)
        return QStringLiteral("cannot write the video scene into %1").arg(dir);
    QFile::remove(d.filePath("video"));
    if (!QFile::link(QFileInfo(file).absoluteFilePath(), d.filePath("video")))
        return QStringLiteral("cannot link %1").arg(file);
    return {};
}
