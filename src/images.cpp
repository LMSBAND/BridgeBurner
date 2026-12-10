#include "images.h"

#include "apps.h"
#include "config.h"

#include <cmath>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMutex>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <QTransform>

#include <cstring>

namespace bb {

namespace {

QMutex g_darktable;     // one darktable-cli at a time: thumbnails are asked for many at once

// ---- the JPEG inside a RAW file --------------------------------------------------
struct Embedded {
    qint64 at = -1;
    int width = 0, height = 0;
};

// Whether a JPEG that can be read starts at d[at] (which is FF D8), and how
// large it is: its segments are walked to its frame header. A lossless one
// (the raw itself, in some cameras' files) is not one.
bool jpegAt(const uchar *d, qint64 n, qint64 at, int *width, int *height)
{
    qint64 p = at + 2;
    for (int segments = 0; segments < 200; ++segments) {
        if (p + 4 > n || d[p] != 0xFF)
            return false;
        while (p < n && d[p] == 0xFF)
            ++p;
        if (p >= n)
            return false;
        const uchar marker = d[p++];
        if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) {
            if (p + 7 > n)
                return false;
            *height = d[p + 3] << 8 | d[p + 4];
            *width = d[p + 5] << 8 | d[p + 6];
            return *width > 0 && *height > 0;
        }
        const bool segment = (marker >= 0xE0 && marker <= 0xEF) || marker == 0xDB || marker == 0xC4 || marker == 0xFE || marker == 0xDD;
        if (!segment || p + 2 > n)
            return false;
        const int length = d[p] << 8 | d[p + 1];
        if (length < 2)
            return false;
        p += length;
    }
    return false;
}

Embedded largestJpeg(const uchar *d, qint64 n)
{
    Embedded best;
    if (n < 4)
        return best;
    const uchar *p = d, *end = d + n - 3;
    while (p < end && (p = static_cast<const uchar *>(std::memchr(p, 0xFF, end - p)))) {
        int w = 0, h = 0;
        if (p[1] == 0xD8 && p[2] == 0xFF && jpegAt(d, n, p - d, &w, &h) && qint64(w) * h > qint64(best.width) * best.height)
            best = {p - d, w, h};
        ++p;
    }
    return best;
}

// ---- TIFF directories: which way up a RAW is, when a JPEG was taken ----------------
struct Tiff {
    const uchar *t = nullptr;
    qint64 n = 0;
    bool little = true, ok = false;
    Tiff(const uchar *data, qint64 size) : t(data), n(size)
    {
        if (n < 16)
            return;
        little = t[0] == 'I' && t[1] == 'I';
        if (!little && !(t[0] == 'M' && t[1] == 'M'))
            return;
        const int magic = u16(2);       // 42; Olympus and Panasonic have their own
        ok = magic == 42 || magic == 0x4F52 || magic == 0x5352 || magic == 0x55;
    }
    int u16(qint64 at) const { return little ? t[at] | t[at + 1] << 8 : t[at] << 8 | t[at + 1]; }
    qint64 u32(qint64 at) const
    {
        return little ? qint64(t[at]) | qint64(t[at + 1]) << 8 | qint64(t[at + 2]) << 16 | qint64(t[at + 3]) << 24
                      : qint64(t[at]) << 24 | qint64(t[at + 1]) << 16 | qint64(t[at + 2]) << 8 | qint64(t[at + 3]);
    }
    // Where a tag's entry is in the directory at `ifd`; -1 if it has none.
    qint64 entry(qint64 ifd, int tag) const
    {
        if (!ok || ifd < 8 || ifd + 2 > n)
            return -1;
        const int count = u16(ifd);
        for (int i = 0; i < count; ++i) {
            const qint64 at = ifd + 2 + qint64(i) * 12;
            if (at + 12 > n)
                return -1;
            if (u16(at) == tag)
                return at;
        }
        return -1;
    }
    int orientation() const
    {
        if (!ok)
            return 0;
        const qint64 at = entry(u32(4), 0x0112);
        const int v = at < 0 ? 0 : u16(at + 8);
        return v >= 1 && v <= 8 ? v : 0;
    }
};

// Which way up a RAW file says it is (1 to 8, as EXIF counts; 0: it does not say).
int rawOrientation(const uchar *d, qint64 n)
{
    const int own = Tiff(d, n).orientation();
    if (own)
        return own;
    // Canon's CR3 is not a TIFF, but has one in its CMT1 box.
    const QByteArray head = QByteArray::fromRawData(reinterpret_cast<const char *>(d), int(qMin<qint64>(n, 1 << 20)));
    const int at = head.indexOf("CMT1");
    return at < 0 ? 0 : Tiff(d + at + 4, n - at - 4).orientation();
}

QImage upright(const QImage &image, int orientation)
{
    QTransform turn;
    switch (orientation) {
    case 2: return image.mirrored(true, false);
    case 3: turn.rotate(180); break;
    case 4: return image.mirrored(false, true);
    case 5: return image.mirrored(true, false).transformed(QTransform().rotate(270));
    case 6: turn.rotate(90); break;
    case 7: return image.mirrored(true, false).transformed(QTransform().rotate(90));
    case 8: turn.rotate(270); break;
    default: return image;
    }
    return image.transformed(turn);
}

void bounded(QImageReader &reader, int bound)
{
    const QSize size = reader.size();
    if (bound > 0 && size.isValid() && (size.width() > bound || size.height() > bound))
        reader.setScaledSize(size.scaled(bound, bound, Qt::KeepAspectRatio));
}

qint64 mtimeMs(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() ? info.lastModified().toMSecsSinceEpoch() : 0;
}

// What a cached picture's name is made from: the file's time, and its sidecar's when darktable has edited it.
QString editStamp(const QString &file)
{
    QString stamp = QString::number(mtimeMs(file));
    if (hasDarktableEdits(file))
        stamp += ":dt" + QString::number(mtimeMs(sidecarPath(file)));
    return stamp;
}

QString stamped(const QString &file, const QString &stamp)
{
    return QString::fromLatin1(QCryptographicHash::hash((file + ":" + stamp).toUtf8(), QCryptographicHash::Md5).toHex().left(12));
}

QString madeDir(const QString &path)
{
    QDir().mkpath(path);
    return path;
}

}  // namespace

// ---- darktable's sidecar ----------------------------------------------------------------

QString sidecarPath(const QString &raw)
{
    return raw + ".xmp";
}

bool hasDarktableEdits(const QString &raw)
{
    if (!isRawExt(extOf(raw)))
        return false;
    QFile f(sidecarPath(raw));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QString data = QString::fromUtf8(f.readAll());
    // What darktable puts in the history by itself is not an edit.
    static const QSet<QString> pipeline = {"rawprepare", "demosaic", "colorin", "colorout", "gamma", "temperature", "highlights"};
    static const QSet<QString> automatic = {"scene-referred default", "auto"};
    static const QRegularExpression endRx(R"rx(darktable:history_end="(\d+)")rx");
    static const QRegularExpression entryRx(R"rx(<rdf:li\b[^>]*darktable:operation=[^>]*>)rx");
    static const QRegularExpression opRx(R"rx(darktable:operation="([^"]*)")rx");
    static const QRegularExpression nameRx(R"rx(darktable:multi_name="([^"]*)")rx");
    const int historyEnd = endRx.match(data).captured(1).toInt();
    int i = 0;
    for (auto it = entryRx.globalMatch(data); it.hasNext() && i < historyEnd; ++i) {
        const QString entry = it.next().captured(0);
        const QString op = opRx.match(entry).captured(1), name = nameRx.match(entry).captured(1);
        if (pipeline.contains(op) || automatic.contains(name) || name.startsWith("_builtin_"))
            continue;
        return true;
    }
    return false;
}

// ---- reading ---------------------------------------------------------------------------

QImage rawPreview(const QString &rawPath, int bound)
{
    QFile f(rawPath);
    if (!f.open(QIODevice::ReadOnly))
        return QImage();
    const qint64 n = f.size();
    uchar *d = n > 0 ? f.map(0, n) : nullptr;
    if (!d)
        return QImage();
    QImage image;
    const Embedded found = largestJpeg(d, n);
    if (found.at >= 0) {
        QByteArray bytes = QByteArray::fromRawData(reinterpret_cast<const char *>(d + found.at), int(qMin<qint64>(n - found.at, 1 << 30)));
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "jpeg");
        reader.setAutoTransform(true);
        bounded(reader, bound);
        const bool says = reader.transformation() != QImageIOHandler::TransformationNone;
        image = reader.read();
        if (!image.isNull() && !says)       // the JPEG does not say which way is up: the RAW around it does
            image = upright(image, rawOrientation(d, n));
    }
    f.unmap(d);
    return image;
}

QImage loadImage(const QString &path, int bound)
{
    if (isRawExt(extOf(path)))
        return rawPreview(path, bound);
    QImageReader reader(path);
    reader.setAutoTransform(true);
    bounded(reader, bound);
    return reader.read();
}

QString exifDate(const QString &jpegPath)
{
    QFile f(jpegPath);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    const QByteArray head = f.read(256 * 1024);
    const uchar *d = reinterpret_cast<const uchar *>(head.constData());
    const qint64 n = head.size();
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8)
        return QString();
    for (qint64 p = 2; p + 4 <= n && d[p] == 0xFF;) {
        const uchar marker = d[p + 1];
        const int length = d[p + 2] << 8 | d[p + 3];
        if (marker == 0xDA || length < 2)
            break;
        if (marker == 0xE1 && p + 10 <= n && !std::memcmp(d + p + 4, "Exif\0\0", 6)) {
            const Tiff tiff(d + p + 10, qMin<qint64>(n - p - 10, length - 8));
            const qint64 pointer = tiff.ok ? tiff.entry(tiff.u32(4), 0x8769) : -1;      // to the Exif directory
            const qint64 taken = pointer < 0 ? -1 : tiff.entry(tiff.u32(pointer + 8), 0x9003);     // DateTimeOriginal
            if (taken < 0)
                return QString();
            const qint64 at = tiff.u32(taken + 8);
            if (at + 10 > tiff.n)
                return QString();
            QString date = QString::fromLatin1(reinterpret_cast<const char *>(tiff.t + at), 10);      // "2024:01:15"
            date.replace(':', '-');
            static const QRegularExpression rx(R"(^\d{4}-\d{2}-\d{2}$)");
            return rx.match(date).hasMatch() ? date : QString();
        }
        p += 2 + length;
    }
    return QString();
}

PhotoFacts jpegFacts(const QString &jpegPath)
{
    PhotoFacts facts;
    {
        QImageReader reader(jpegPath);
        const QSize size = reader.size();
        const bool onSide = reader.transformation() & QImageIOHandler::TransformationRotate90;
        facts.width = onSide ? size.height() : size.width();
        facts.height = onSide ? size.width() : size.height();
    }
    QFile f(jpegPath);
    if (!f.open(QIODevice::ReadOnly))
        return facts;
    const QByteArray head = f.read(256 * 1024);
    const uchar *d = reinterpret_cast<const uchar *>(head.constData());
    const qint64 n = head.size();
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8)
        return facts;
    for (qint64 p = 2; p + 4 <= n && d[p] == 0xFF;) {
        const uchar marker = d[p + 1];
        const int length = d[p + 2] << 8 | d[p + 3];
        if (marker == 0xDA || length < 2)
            break;
        if (marker == 0xE1 && p + 10 <= n && !std::memcmp(d + p + 4, "Exif\0\0", 6)) {
            const Tiff tiff(d + p + 10, qMin<qint64>(n - p - 10, length - 8));
            if (!tiff.ok)
                return facts;
            // An entry is its tag, what kind of thing it is, how many, and the thing (or where it is).
            const auto text = [&tiff](qint64 at) {
                if (at < 0)
                    return QString();
                const qint64 count = tiff.u32(at + 4), from = count <= 4 ? at + 8 : tiff.u32(at + 8);
                if (count <= 0 || from + count > tiff.n)
                    return QString();
                QByteArray bytes(reinterpret_cast<const char *>(tiff.t + from), int(count));
                const int end = bytes.indexOf('\0');
                return QString::fromLatin1(end < 0 ? bytes : bytes.left(end)).trimmed();
            };
            const auto number = [&tiff](qint64 at) {
                if (at < 0)
                    return 0.0;
                const int kind = tiff.u16(at + 2);
                if (kind == 3)
                    return double(tiff.u16(at + 8));
                if (kind == 4)
                    return double(tiff.u32(at + 8));
                const qint64 from = tiff.u32(at + 8);
                if ((kind != 5 && kind != 10) || from + 8 > tiff.n)
                    return 0.0;
                const double over = double(tiff.u32(from + 4));
                return over == 0 ? 0.0 : double(tiff.u32(from)) / over;
            };
            const qint64 first = tiff.u32(4);
            const QString make = text(tiff.entry(first, 0x010F)), model = text(tiff.entry(first, 0x0110));
            facts.camera = model.startsWith(make.section(' ', 0, 0), Qt::CaseInsensitive) || make.isEmpty() ? model : make + " " + model;
            const qint64 pointer = tiff.entry(first, 0x8769);
            if (pointer < 0)
                return facts;
            const qint64 exif = tiff.u32(pointer + 8);
            facts.shutter = number(tiff.entry(exif, 0x829A));
            facts.aperture = number(tiff.entry(exif, 0x829D));
            facts.iso = number(tiff.entry(exif, 0x8827));
            facts.focal = number(tiff.entry(exif, 0x920A));
            facts.lens = text(tiff.entry(exif, 0xA434));
            const QString taken = text(tiff.entry(exif, 0x9003));       // "2024:01:15 14:22:07"
            static const QRegularExpression rx(R"(^(\d{4}):(\d{2}):(\d{2}) (\d{2}:\d{2}))");
            const QRegularExpressionMatch m = rx.match(taken);
            if (m.hasMatch())
                facts.taken = QStringLiteral("%1-%2-%3 %4").arg(m.captured(1), m.captured(2), m.captured(3), m.captured(4));
            return facts;
        }
        p += 2 + length;
    }
    return facts;
}

QString factsLine(const PhotoFacts &facts, qint64 fileSize)
{
    QStringList said;
    const auto plain = [](double v) {       // 2.8, and 4 (not 4.0)
        return QString::number(v, 'f', std::fabs(v - std::round(v)) < 0.05 ? 0 : 1);
    };
    if (facts.iso > 0)
        said << QStringLiteral("ISO %1").arg(qRound(facts.iso));
    if (facts.shutter > 0)
        said << (facts.shutter < 0.4 ? QStringLiteral("1/%1 s").arg(qRound(1.0 / facts.shutter)) : QStringLiteral("%1 s").arg(plain(facts.shutter)));
    if (facts.aperture > 0)
        said << QStringLiteral("f/%1").arg(plain(facts.aperture));
    if (facts.focal > 0)
        said << QStringLiteral("%1 mm").arg(facts.focal < 20 ? plain(facts.focal) : QString::number(qRound(facts.focal)));
    if (!facts.camera.isEmpty())
        said << facts.camera;
    if (facts.lens.contains(QRegularExpression(QStringLiteral("[A-Za-z0-9]"))))     // (a camera that does not know its lens says "----")
        said << facts.lens;
    if (facts.width > 0 && facts.height > 0)
        said << QStringLiteral("%1 \u00D7 %2").arg(facts.width).arg(facts.height);
    if (fileSize > 0)
        said << formatSize(fileSize);
    if (!facts.taken.isEmpty())
        said << facts.taken;
    return said.join(QStringLiteral(" \u00B7 "));
}

bool saveJpeg(const QImage &image, const QString &path, int quality)
{
    if (image.isNull())
        return false;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    const QImage plain = image.hasAlphaChannel() ? image.convertToFormat(QImage::Format_RGB888) : image;
    return plain.save(&out, "JPEG", quality) && out.commit();
}

// ---- what a project keeps ----------------------------------------------------------------

QString thumbnailDir(const QString &projectPath)
{
    return madeDir(projectPath + "/.thumbnails");
}

QString previewDir(const QString &projectPath)
{
    return madeDir(projectPath + "/.previews");
}

QString thumbnailFile(const QString &file, const QString &projectPath)
{
    return thumbnailDir(projectPath) + "/" + stemOf(file) + "_" + stamped(file, editStamp(file)) + ".jpg";
}

QString thumbnail(const QString &file, const QString &projectPath)
{
    const QString path = thumbnailFile(file, projectPath);
    if (QFileInfo::exists(path))
        return path;
    QImage image;
    if (isVideoExt(extOf(file))) {
        // (the still the project keeps of it, smaller)
        image = preview(file, projectPath, VideoStillSize);
        if (!image.isNull())
            image = image.scaled(ThumbnailSize, ThumbnailSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    } else if (isRawExt(extOf(file))) {
        const QString render = darktableRender(file, projectPath);
        if (!render.isEmpty())
            image = loadImage(render, ThumbnailSize);
        if (image.isNull())
            image = rawPreview(file, ThumbnailSize);
    } else {
        image = loadImage(file, ThumbnailSize);
    }
    return saveJpeg(image, path, ThumbnailQuality) ? path : QString();
}

QString darktableRender(const QString &raw, const QString &projectPath, bool always)
{
    if (!always && !hasDarktableEdits(raw))
        return QString();
    const QString dir = previewDir(projectPath), base = stemOf(raw);
    const QString render = dir + "/" + base + "_" + stamped(raw, editStamp(raw)) + "_dt.jpg";
    if (QFileInfo::exists(render))
        return render;
    const QStringList cli = findDarktableCli();
    if (cli.isEmpty())
        return QString();

    QMutexLocker lock(&g_darktable);
    if (QFileInfo::exists(render))
        return render;
    // darktable-cli picks a name of its own if the one it is given exists: it renders into a folder of its own.
    QTemporaryDir tmp(dir + "/dt_XXXXXX");
    if (!tmp.isValid())
        return QString();
    const QString out = tmp.path() + "/render.jpg";
    QStringList cmd = cli;
    cmd << raw;
    if (QFileInfo::exists(sidecarPath(raw)))
        cmd << sidecarPath(raw);
    cmd << out << "--width" << QString::number(PreviewMax) << "--height" << QString::number(PreviewMax)
        << "--hq" << "false" << "--apply-custom-presets" << "false";
    const Ran ran = runProgram(cmd, 120000);
    if (!ran.ok || !QFileInfo::exists(out)) {
        qWarning("darktable-cli could not render %s: %s", qPrintable(QFileInfo(raw).fileName()), qPrintable(ran.err.left(300)));
        return QString();
    }
    // Earlier renders of this file are of an earlier edit.
    static const QRegularExpression stampRx(R"(^_[0-9a-f]{12}_dt\.jpg$)");
    for (const QString &name : QDir(dir).entryList(QDir::Files)) {
        if (name.startsWith(base + "_") && stampRx.match(name.mid(base.size())).hasMatch())
            QFile::remove(dir + "/" + name);
    }
    return QFile::rename(out, render) ? render : QString();
}

QImage videoStill(const QString &videoPath, int bound)
{
    const QString ffmpeg = findFfmpeg();
    if (ffmpeg.isEmpty())
        return QImage();
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return QImage();
    const QString out = tmp.path() + "/still.jpg";
    // A second in, where there is usually a picture already; from the start if the video is shorter than that.
    for (const char *at : {"1", "0"}) {
        QStringList cmd{ffmpeg, "-v", "error", "-y", "-ss", QString::fromLatin1(at), "-i", videoPath, "-frames:v", "1", "-q:v", "3"};
        if (bound > 0)
            cmd << "-vf" << QStringLiteral("scale=w='min(%1,iw)':h='min(%1,ih)':force_original_aspect_ratio=decrease").arg(bound);    // (made smaller, never larger)
        cmd << out;
        const Ran ran = runProgram(cmd, 60000);
        const QImage image = ran.ok ? QImage(out) : QImage();
        if (!image.isNull())
            return image;
    }
    return QImage();
}

QString previewFile(const QString &file, const QString &projectPath, int bound)
{
    return previewDir(projectPath) + "/" + stemOf(file) + "_" + stamped(file, editStamp(file)) + "_p" + QString::number(bound) + ".jpg";
}

// What is shown of a file, made from the file itself.
static QImage madePreview(const QString &file, const QString &projectPath, int bound)
{
    if (isVideoExt(extOf(file)))
        return videoStill(file, bound);
    if (!isRawExt(extOf(file)))
        return loadImage(file, bound);
    const QString render = darktableRender(file, projectPath);
    QImage image = render.isEmpty() ? QImage() : loadImage(render, bound);
    if (image.isNull())
        image = rawPreview(file, bound);
    if (image.isNull()) {       // no JPEG in it: darktable develops it
        const QString developed = darktableRender(file, projectPath, true);
        if (!developed.isEmpty())
            image = loadImage(developed, bound);
    }
    return image;
}

QImage preview(const QString &file, const QString &projectPath, int bound)
{
    if (bound <= 0 || projectPath.isEmpty())
        return madePreview(file, projectPath, bound);
    const bool video = isVideoExt(extOf(file));
    if (video)
        bound = qMin(bound, int(VideoStillSize));       // (a small one is all that is kept of a video)
    const QString kept = previewFile(file, projectPath, bound);
    if (QFileInfo::exists(kept)) {
        const QImage image(kept);
        if (!image.isNull())
            return image;
    }
    const QImage image = madePreview(file, projectPath, bound);
    if (image.isNull())
        return image;
    // A picture that is no larger than it is shown is read as quickly from its own file: only what was made smaller
    // (or taken out of a RAW file, or a video) is kept.
    bool keep = video || isRawExt(extOf(file));
    if (!keep) {
        const QSize whole = QImageReader(file).size();
        keep = !whole.isValid() || qMax(whole.width(), whole.height()) > bound;
    }
    if (keep && saveJpeg(image, kept, PreviewQuality)) {
        // The ones of this file as it is, kept for another size of window, are done with.
        static const QRegularExpression stampRx(R"(^_[0-9a-f]{12}_p\d+\.jpg$)");
        const QString dir = QFileInfo(kept).absolutePath(), base = stemOf(file), name = QFileInfo(kept).fileName();
        const QString mine = "_" + stamped(file, editStamp(file)) + "_p";
        for (const QString &other : QDir(dir).entryList({base + "_*_p*.jpg"}, QDir::Files)) {
            const QString rest = other.mid(base.size());
            // (only this file's own: another of the same name, a JPEG beside a RAW, has another stamp)
            if (other != name && stampRx.match(rest).hasMatch() && rest.startsWith(mine))
                QFile::remove(dir + "/" + other);
        }
    }
    return image;
}

bool exportFullJpeg(const QString &src, const QString &out, QString *error)
{
    auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    const QString outDir = QFileInfo(out).absolutePath(), ext = extOf(src);
    if (!QDir().mkpath(outDir))
        return fail(QStringLiteral("Cannot create %1").arg(outDir));
    if (!isRawExt(ext)) {
        if (ext == ".jpg" || ext == ".jpeg") {
            QFile::remove(out);
            return QFile::copy(src, out) ? true : fail(QStringLiteral("Could not copy %1").arg(QFileInfo(src).fileName()));
        }
        return saveJpeg(loadImage(src), out, 95) ? true : fail(QStringLiteral("Could not convert %1").arg(QFileInfo(src).fileName()));
    }
    const QStringList cli = findDarktableCli();
    if (cli.isEmpty())
        return fail(QStringLiteral("darktable not installed - needed for RAW export"));
    QMutexLocker lock(&g_darktable);
    QTemporaryDir tmp(outDir + "/dt_export_XXXXXX");
    if (!tmp.isValid())
        return fail(QStringLiteral("Cannot write to %1").arg(outDir));
    const QString made = tmp.path() + "/export.jpg";
    QStringList cmd = cli;
    cmd << src;
    if (QFileInfo::exists(sidecarPath(src)))
        cmd << sidecarPath(src);
    cmd << made << "--hq" << "true" << "--apply-custom-presets" << "false" << "--core" << "--conf" << "plugins/imageio/format/jpeg/quality=95";
    const Ran ran = runProgram(cmd, 300000);
    if (!ran.ok || !QFileInfo::exists(made))
        return fail(QStringLiteral("darktable-cli export failed: %1").arg(ran.err.left(200)));
    QFile::remove(out);
    return QFile::rename(made, out) ? true : fail(QStringLiteral("Could not write %1").arg(out));
}

}  // namespace bb
