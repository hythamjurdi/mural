#include "projectinfo.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <QImageReader>
#include <QtEndian>

namespace {

const QStringList kVideoExt = {"mp4", "webm", "mkv", "mov", "avi", "m4v", "gif"};
const QStringList kImageExt = {"jpg", "jpeg", "png", "webp", "bmp"};
const QStringList kPreviewNames = {"preview.gif", "preview.jpg", "preview.png", "preview.webp"};

QString cleanLabel(QString text, const QString &key)
{
    static const QRegularExpression tags(QStringLiteral("<[^>]*>"));
    text.remove(tags);
    text = text.trimmed();
    if (text.isEmpty())
        text = key;
    if (text.startsWith(QLatin1String("ui_browse_properties_")))
        text = text.mid(21);
    else if (text.startsWith(QLatin1String("ui_")))
        text = text.mid(3);
    if (!text.contains(' ') && text.contains('_'))
        text.replace('_', ' ');
    if (!text.isEmpty())
        text[0] = text[0].toUpper();
    return text;
}

QVariantList normaliseProperties(const QJsonObject &props)
{
    struct Entry {
        int order;
        QVariantMap map;
    };
    QList<Entry> entries;
    for (auto it = props.begin(); it != props.end(); ++it) {
        const QJsonObject p = it.value().toObject();
        QString type = p.value("type").toString().toLower();
        if (type.isEmpty())
            continue;
        QVariantMap m;
        m["key"] = it.key();
        m["type"] = type; // slider | bool | color | combo | textinput | text | file | directory | usershortcut
        m["label"] = cleanLabel(p.value("text").toString(), it.key());
        m["value"] = p.value("value").toVariant();
        m["defaultValue"] = p.value("value").toVariant();
        if (p.contains("min")) m["min"] = p.value("min").toDouble();
        if (p.contains("max")) m["max"] = p.value("max").toDouble();
        m["step"] = p.contains("step") ? p.value("step").toDouble() : (p.value("fraction").toBool() ? 0.01 : 1.0);
        m["fraction"] = p.value("fraction").toBool() || (p.contains("precision") && p.value("precision").toInt() > 0);
        if (p.contains("condition")) m["condition"] = p.value("condition").toString();
        if (p.contains("options")) {
            QVariantList opts;
            for (const auto &o : p.value("options").toArray()) {
                const QJsonObject oo = o.toObject();
                opts << QVariantMap{{"label", cleanLabel(oo.value("label").toString(), oo.value("value").toVariant().toString())},
                                    {"value", oo.value("value").toVariant()}};
            }
            m["options"] = opts;
        }
        entries.append({p.value("order").toInt(1000), m});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.order < b.order; });
    QVariantList out;
    for (const auto &e : entries)
        out << e.map;
    return out;
}

} // namespace

namespace {

quint32 be32(const uchar *p) { return (quint32(p[0]) << 24) | (quint32(p[1]) << 16) | (quint32(p[2]) << 8) | p[3]; }

// scene.json inside scene.pkg ("PKGV00xx": name/offset/size table, then the data)
QByteArray pkgEntry(const QString &pkgPath, const QString &want)
{
    QFile f(pkgPath);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    auto u32 = [&f](bool *ok) {
        quint32 v = 0;
        *ok = f.read(reinterpret_cast<char *>(&v), 4) == 4;
        return qFromLittleEndian(v);
    };
    bool ok = true;
    const quint32 magicLen = u32(&ok);
    if (!ok || magicLen > 64)
        return {};
    f.skip(magicLen);
    const quint32 count = u32(&ok);
    if (!ok || count > 100000)
        return {};
    qint64 off = -1, size = 0;
    for (quint32 i = 0; i < count; i++) {
        const quint32 nlen = u32(&ok);
        if (!ok || nlen > 4096)
            return {};
        const QString name = QString::fromUtf8(f.read(nlen));
        const quint32 o = u32(&ok), s = u32(&ok);
        if (!ok)
            return {};
        if (off < 0 && name == want) {
            off = o;
            size = s;
        }
    }
    if (off < 0 || size <= 0 || size > 64 * 1024 * 1024)
        return {};
    if (!f.seek(f.pos() + off))
        return {};
    return f.read(size);
}

void sceneSize(const QByteArray &json, int *w, int *h)
{
    const QJsonObject g = QJsonDocument::fromJson(json).object().value("general").toObject();
    const QJsonValue op = g.value("orthogonalprojection");
    if (op.isObject() && !op.toObject().value("auto").toBool()) {
        *w = op.toObject().value("width").toInt();
        *h = op.toObject().value("height").toInt();
    }
    // no orthogonal projection, or "auto": a 3D or resizable scene that fits any screen
}

// MP4/MOV: the first video track's tkhd width/height
bool mp4Size(QFile &f, qint64 begin, qint64 end, int depth, int *w, int *h)
{
    qint64 pos = begin;
    while (pos + 8 <= end) {
        if (!f.seek(pos))
            return false;
        uchar hdr[16];
        if (f.read(reinterpret_cast<char *>(hdr), 8) != 8)
            return false;
        qint64 size = be32(hdr);
        const QByteArray type(reinterpret_cast<const char *>(hdr + 4), 4);
        qint64 head = 8;
        if (size == 1) {
            if (f.read(reinterpret_cast<char *>(hdr + 8), 8) != 8)
                return false;
            size = (qint64(be32(hdr + 8)) << 32) | be32(hdr + 12);
            head = 16;
        } else if (size == 0) {
            size = end - pos;
        }
        if (size < head)
            return false;
        if (type == "moov" || type == "trak") {
            if (depth < 3 && mp4Size(f, pos + head, pos + size, depth + 1, w, h))
                return true;
        } else if (type == "tkhd") {
            const QByteArray d = f.read(qMin<qint64>(size - head, 128));
            const int v = d.isEmpty() ? 0 : uchar(d[0]);
            const int at = v == 1 ? 4 + 8 + 8 + 4 + 4 + 8 + 8 + 2 + 2 + 2 + 2 + 36 : 4 + 4 + 4 + 4 + 4 + 4 + 8 + 2 + 2 + 2 + 2 + 36;
            if (d.size() >= at + 8) {
                const auto *p = reinterpret_cast<const uchar *>(d.constData()) + at;
                const int tw = int(be32(p) >> 16), th = int(be32(p + 4) >> 16);
                if (tw > 0 && th > 0) {
                    *w = tw;
                    *h = th;
                    return true;
                }
            }
        }
        pos += size;
    }
    return false;
}

// WebM/MKV: PixelWidth (B0) and PixelHeight (BA) inside the Video element (E0)
bool webmSize(QFile &f, int *w, int *h)
{
    const QByteArray d = f.read(2 * 1024 * 1024);
    const auto *p = reinterpret_cast<const uchar *>(d.constData());
    const int n = d.size();
    auto vint = [&](int &i, bool keepMarker) -> qint64 {
        if (i >= n)
            return -1;
        int len = 1;
        uchar first = p[i];
        while (len <= 8 && !(first & (0x80 >> (len - 1))))
            len++;
        if (len > 8 || i + len > n)
            return -1;
        qint64 v = keepMarker ? first : (first & (0xFF >> len));
        for (int k = 1; k < len; k++)
            v = (v << 8) | p[i + k];
        i += len;
        return v;
    };
    for (int s = 0; s + 4 < n; s++) {
        if (p[s] != 0xE0)
            continue;
        int i = s + 1;
        const qint64 size = vint(i, false);
        if (size <= 0 || size > 256 || i + size > n)
            continue;
        const int end = i + int(size);
        int tw = 0, th = 0;
        while (i < end) {
            const qint64 id = vint(i, true);
            const qint64 len = vint(i, false);
            if (id < 0 || len < 0 || len > 8 || i + len > end)
                break;
            qint64 val = 0;
            for (int k = 0; k < len; k++)
                val = (val << 8) | p[i + k];
            if (id == 0xB0)
                tw = int(val);
            else if (id == 0xBA)
                th = int(val);
            i += int(len);
        }
        if (tw >= 16 && th >= 16 && tw <= 16384 && th <= 16384) {
            *w = tw;
            *h = th;
            return true;
        }
    }
    return false;
}

} // namespace

namespace Projects {

void readResolution(ProjectInfo &info)
{
    info.width = info.height = 0;
    if (info.type == QLatin1String("scene")) {
        if (QFileInfo::exists(info.path + "/scene.pkg"))
            sceneSize(pkgEntry(info.path + "/scene.pkg", QStringLiteral("scene.json")), &info.width, &info.height);
        else {
            QFile f(info.entryFile.isEmpty() ? info.path + "/scene.json" : info.entryFile);
            if (f.open(QIODevice::ReadOnly))
                sceneSize(f.readAll(), &info.width, &info.height);
        }
    } else if (info.type == QLatin1String("video")) {
        QFile f(info.entryFile);
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QString ext = QFileInfo(info.entryFile).suffix().toLower();
        if (ext == QLatin1String("webm") || ext == QLatin1String("mkv"))
            webmSize(f, &info.width, &info.height);
        else
            mp4Size(f, 0, f.size(), 0, &info.width, &info.height);
    } else if (info.type == QLatin1String("image")) {
        // imported pictures: the image header has the size
        QImageReader r(info.entryFile);
        const QSize s = r.size();
        if (s.isValid()) {
            info.width = s.width();
            info.height = s.height();
        }
    }
    // web wallpapers scale to the screen
}


bool isMediaFile(const QString &path)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    return kVideoExt.contains(ext) || kImageExt.contains(ext);
}

QString typeForMedia(const QString &path)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    if (kVideoExt.contains(ext))
        return QStringLiteral("video");
    if (kImageExt.contains(ext))
        return QStringLiteral("image");
    return QStringLiteral("unknown");
}

QString idFor(const QString &path)
{
    QFileInfo fi(path);
    return fi.isDir() ? fi.fileName() : fi.completeBaseName();
}

ProjectInfo read(const QString &pathOrFolder)
{
    ProjectInfo info;
    QString path = pathOrFolder;
    if (path.startsWith(QLatin1String("file://")))
        path = QUrl(path).toLocalFile();
    QFileInfo fi(path);
    if (!fi.exists())
        return info;

    info.path = fi.absoluteFilePath();
    info.id = idFor(info.path);
    info.added = fi.lastModified();

    // A plain media file (imported video / image)
    if (fi.isFile() && isMediaFile(info.path)) {
        info.type = typeForMedia(info.path);
        info.title = fi.completeBaseName();
        info.entryFile = info.path;
        info.preview = info.type == QLatin1String("image") ? info.path : QString();
        info.contentRating = QStringLiteral("Everyone");
        info.valid = true;
        info.supported = true;
        return info;
    }

    const QString folder = fi.isDir() ? info.path : fi.absolutePath();
    QFile f(folder + "/project.json");
    if (!f.open(QIODevice::ReadOnly))
        return info;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (!doc.isObject())
        return info;
    const QJsonObject o = doc.object();

    info.path = folder;
    info.id = QFileInfo(folder).fileName();
    info.title = o.value("title").toString(info.id);
    info.type = o.value("type").toString().toLower();
    info.description = o.value("description").toString();
    info.contentRating = o.value("contentrating").toString(QStringLiteral("Everyone"));
    for (const auto &t : o.value("tags").toArray())
        info.tags << t.toString();
    info.workshopId = o.value("workshopid").toVariant().toLongLong();
    if (info.workshopId == 0)
        info.workshopId = info.id.toLongLong();

    const QString file = o.value("file").toString();
    if (!file.isEmpty())
        info.entryFile = QDir(folder).absoluteFilePath(file);

    const QString preview = o.value("preview").toString();
    if (!preview.isEmpty() && QFileInfo::exists(folder + "/" + preview)) {
        info.preview = folder + "/" + preview;
    } else {
        for (const QString &n : kPreviewNames)
            if (QFileInfo::exists(folder + "/" + n)) {
                info.preview = folder + "/" + n;
                break;
            }
    }

    // Older projects sometimes omit "type": guess from the entry file.
    if (info.type.isEmpty()) {
        const QString ext = QFileInfo(file).suffix().toLower();
        if (ext == QLatin1String("html") || ext == QLatin1String("htm"))
            info.type = QStringLiteral("web");
        else if (ext == QLatin1String("json") || QFileInfo::exists(folder + "/scene.pkg"))
            info.type = QStringLiteral("scene");
        else if (kVideoExt.contains(ext))
            info.type = QStringLiteral("video");
        else
            info.type = QStringLiteral("unknown");
    }

    info.properties = normaliseProperties(o.value("general").toObject().value("properties").toObject());
    info.valid = true;

    // Mural: a preset is settings (and often a picture or video) for another workshop wallpaper,
    // named by "dependency". Without that wallpaper there is nothing to run, so play the preset's
    // own background (a video before a picture) as a plain wallpaper when it has one.
    const QString base = o.value("dependency").toVariant().toString();
    if (!base.isEmpty() && (info.type == QLatin1String("unknown") || info.type == QLatin1String("preset"))) {
        info.presetOf = base;
        QString video, image;
        auto consider = [&](const QString &rel) {
            const QString abs = QDir(folder).absoluteFilePath(rel);
            if (!QFileInfo(abs).isFile())
                return;
            const QString t = typeForMedia(abs);
            if (t == QLatin1String("video") && video.isEmpty())
                video = abs;
            else if (t == QLatin1String("image") && image.isEmpty())
                image = abs;
        };
        const QJsonObject preset = o.value("preset").toObject();
        for (auto it = preset.begin(); it != preset.end(); ++it)
            if (it.value().isString() && !it.value().toString().isEmpty())
                consider(it.value().toString());
        if (video.isEmpty() && image.isEmpty())
            for (const QFileInfo &f : QDir(folder + "/files").entryInfoList(QDir::Files, QDir::Name))
                consider(f.absoluteFilePath());
        const QString media = !video.isEmpty() ? video : image;
        if (!media.isEmpty()) {
            info.type = typeForMedia(media);
            info.entryFile = media;
            info.supported = true;
            info.note = QObject::tr("Preset for another wallpaper (Steam item %1) that isn't installed; "
                                    "playing only its background %2.")
                            .arg(base, info.type == QLatin1String("video") ? QObject::tr("video") : QObject::tr("picture"));
        } else {
            info.type = QStringLiteral("preset");
            info.supported = false;
            info.note = QObject::tr("Preset for another wallpaper (Steam item %1) that isn't installed, "
                                    "and it has no picture or video of its own to play.").arg(base);
        }
        return info;
    }

    if (info.type == QLatin1String("scene"))
        info.supported = QFileInfo::exists(folder + "/scene.pkg") || QFileInfo::exists(folder + "/scene.json")
            || QFileInfo::exists(info.entryFile);
    else if (info.type == QLatin1String("video") || info.type == QLatin1String("web"))
        info.supported = QFileInfo::exists(info.entryFile);
    else
        info.supported = false; // application (.exe) / preset
    return info;
}

} // namespace Projects

QVariantMap ProjectInfo::toMap() const
{
    return {
        {"valid", valid},
        {"supported", supported},
        {"id", id},
        {"path", path},
        {"title", title},
        {"type", type},
        {"entryFile", entryFile},
        {"preview", preview.isEmpty() ? QString() : QUrl::fromLocalFile(preview).toString()},
        {"description", description},
        {"contentRating", contentRating},
        {"tags", tags},
        {"properties", properties},
        {"workshopId", QString::number(workshopId)},
        {"width", width},
        {"height", height},
        {"builtIn", builtIn},
        {"added", added},
        {"presetOf", presetOf},
        {"note", note},
    };
}
