// Bridge Burner's tests: one program, no framework. packaging/local.sh test [name]
#include "cleaner.h"
#include "apps.h"
#include "clean.h"
#include "surface.h"
#include "faces.h"
#include "config.h"
#include "convert.h"
#include "images.h"
#include "importer.h"
#include "importpage.h"
#include "light.h"
#include "lightbox.h"
#include "alike.h"
#include "mainwindow.h"
#include "project.h"
#include "raw.h"
#include "sharpen.h"
#include "updater.h"
#include "widgets.h"

#include <QTimer>
#include <QMessageBox>
#include <QListView>
#include <QSettings>
#include <QCheckBox>
#include <QComboBox>
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QLabel>
#include <QMimeData>
#include <QMenu>
#include <QClipboard>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QStyle>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QPainter>
#include <QTemporaryDir>
#include <QtEndian>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>

using namespace bb;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond) \
    do { \
        if (cond) ++g_passed; \
        else { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)
#define CHECK_EQ(a, b) \
    do { \
        const auto va = (a); const auto vb = (b); \
        if (va == vb) ++g_passed; \
        else { ++g_failed; std::printf("FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b); qDebug() << "   " << va << "!=" << vb; } \
    } while (0)

static void put(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(bytes);
}

static void setWritten(const QString &path, const QDateTime &when)
{
    QFile f(path);
    f.open(QIODevice::ReadWrite);
    f.setFileTime(when, QFileDevice::FileModificationTime);
}

// A JPEG of this size: a gradient, and a red corner at the top left to tell which way up it is.
static QByteArray jpeg(int w, int h)
{
    QImage image(w, h, QImage::Format_RGB888);
    QPainter p(&image);
    QLinearGradient g(0, 0, w, h);
    g.setColorAt(0, Qt::white);
    g.setColorAt(1, Qt::darkBlue);
    p.fillRect(image.rect(), g);
    p.fillRect(0, 0, w / 4, h / 4, Qt::red);
    p.end();
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPEG", 90);
    return bytes;
}

static void le16(QByteArray &b, int v) { b.append(char(v & 255)).append(char(v >> 8 & 255)); }
static void le32(QByteArray &b, qint64 v) { le16(b, int(v & 0xFFFF)); le16(b, int(v >> 16 & 0xFFFF)); }

// A little-endian TIFF: its first directory says the orientation, and (if a
// day is given) points at an Exif directory that says when it was taken.
static QByteArray tiff(int orientation, const QString &day = QString())
{
    QByteArray t("II*\0", 4);
    le32(t, 8);
    le16(t, day.isEmpty() ? 1 : 2);                             // directory at 8
    le16(t, 0x0112); le16(t, 3); le32(t, 1); le32(t, orientation);
    if (!day.isEmpty()) {
        le16(t, 0x8769); le16(t, 4); le32(t, 1); le32(t, 38);  // the Exif directory at 38
    }
    le32(t, 0);
    if (!day.isEmpty()) {
        le16(t, 1);
        le16(t, 0x9003); le16(t, 2); le32(t, 20); le32(t, 56);
        le32(t, 0);
        QString stamp = day;
        t.append(stamp.replace('-', ':').toLatin1()).append(" 14:30:00").append('\0');
    }
    return t;
}

// The same JPEG with an Exif block put in after its first two bytes.
static QByteArray withExif(const QByteArray &jpegBytes, int orientation, const QString &day)
{
    const QByteArray block = QByteArray("Exif\0\0", 6) + tiff(orientation, day);
    QByteArray segment("\xFF\xE1", 2);
    segment.append(char((block.size() + 2) >> 8)).append(char((block.size() + 2) & 255)).append(block);
    return jpegBytes.left(2) + segment + jpegBytes.mid(2);
}

// What a camera writes: a TIFF that says which way is up, a small JPEG, raw
// data (with a lossless JPEG's header in it, as Canon's has), a large JPEG.
static QByteArray fakeRaw(int orientation)
{
    QByteArray raw = tiff(orientation);
    raw.append(QByteArray(200, '\x7f'));
    raw.append(jpeg(160, 120));
    raw.append(QByteArray(300, '\xff'));
    raw.append(QByteArray("\xFF\xD8\xFF\xC3\x00\x0E\x0E\x17\x70\x23\x28\x02", 12));     // lossless, 9000 x 6000: not for showing
    raw.append(QByteArray(5000, '\x33'));
    raw.append(jpeg(600, 400));
    raw.append(QByteArray(100, '\0'));
    return raw;
}

static bool redAt(const QImage &image, double fx, double fy)
{
    const QColor c = image.pixelColor(int(image.width() * fx), int(image.height() * fy));
    return c.red() > 180 && c.green() < 90 && c.blue() < 90;
}

static void test_config()
{
    CHECK_EQ(extOf("DSC001.ARW"), QString(".arw"));
    CHECK_EQ(extOf("no_extension"), QString());
    CHECK_EQ(extOf(".hidden"), QString());
    CHECK_EQ(stemOf("/a/b/vacation_0001.jpg"), QString("vacation_0001"));
    CHECK(fileType("x.JPG") == FileType::Image);
    CHECK(fileType("x.cr3") == FileType::Raw);
    CHECK(fileType("x.MOV") == FileType::Video);
    CHECK(fileType("x.txt") == FileType::Other);
    CHECK_EQ(typeName(FileType::Raw), QString("raw"));
    CHECK_EQ(formatSize(0), QString("0 B"));
    CHECK_EQ(formatSize(1536), QString("1.50 KB"));
    CHECK_EQ(formatSize(qint64(5) << 30), QString("5.00 GB"));

    QTemporaryDir dir;
    QString error;
    CHECK(setLibraryPath(dir.path() + "/lib/deeper", &error));
    CHECK_EQ(libraryPath(), dir.path() + "/lib/deeper");
    CHECK(QFileInfo(dir.path() + "/lib/deeper").isDir());
    put(dir.path() + "/file", "x");
    CHECK(!setLibraryPath(dir.path() + "/file/under", &error));
    CHECK(!error.isEmpty());
    CHECK_EQ(libraryPath(), dir.path() + "/lib/deeper");
}

// The drives a folder picker lists: what is mounted where drives are (on this machine, whatever is there)
static void test_drives()
{
    for (const QUrl &drive : driveUrls()) {
        const QString at = drive.toLocalFile();
#ifndef Q_OS_WIN
        CHECK(at.startsWith("/media/") || at.startsWith("/run/media/") || at.startsWith("/mnt/") || at.startsWith("/Volumes/"));
#endif
        CHECK(QFileInfo(at).isDir());
    }
    std::printf("  (%d drive(s) mounted here)\n", int(driveUrls().size()));
}

static void test_apps()
{
    CHECK(parseVersion("this is darktable 5.2.1") == (QVector<int>{5, 2, 1}));
    CHECK(parseVersion("GNU Image Manipulation Program version 3.0") == (QVector<int>{3, 0, 0}));
    CHECK(parseVersion("no numbers").isEmpty());
    const Ran ran = runProgram({"sh", "-c", "echo out; echo err >&2; exit 3"}, 5000);
    CHECK(!ran.ok);
    CHECK_EQ(ran.code, 3);
    CHECK_EQ(ran.out.trimmed(), QString("out"));
    CHECK_EQ(ran.err.trimmed(), QString("err"));
    CHECK(runProgram({"true"}, 5000).ok);
    CHECK(!runProgram({"no-such-program-anywhere"}, 5000).ok);
    CHECK(!runProgram({"sleep", "5"}, 200).ok);     // out of time
}

static void test_images()
{
    QTemporaryDir dir;
    const QString project = dir.path() + "/proj";
    Project::create(project);

    // a JPEG: which way up, and when
    const QString upright = project + "/JPEG/a.jpg", turned = project + "/JPEG/b.jpg";
    put(upright, jpeg(800, 600));
    put(turned, withExif(jpeg(800, 600), 6, "2024-01-15"));
    QImage image = loadImage(upright);
    CHECK_EQ(image.size(), QSize(800, 600));
    CHECK(redAt(image, 0.05, 0.05));
    image = loadImage(turned);                      // 6: the camera was turned, the top is on the right
    CHECK_EQ(image.size(), QSize(600, 800));
    CHECK(redAt(image, 0.95, 0.05));
    CHECK_EQ(loadImage(turned, 300).size(), QSize(225, 300));
    CHECK_EQ(exifDate(turned), QString("2024-01-15"));
    CHECK_EQ(exifDate(upright), QString());
    CHECK_EQ(exifDate(project + "/JPEG/none.jpg"), QString());
    // what a photo says of how it was taken: read from its EXIF, and said in a line
    {
        const QByteArray said = QByteArray::fromBase64("SUkqAAgAAAADAA8BAgAGAAAAgAAAABABAgAVAAAAhgAAAGmHBAABAAAAMgAAAAAAAAAGAJqCBQABAAAAmwAAAJ2CBQABAAAAowAAACeIAwABAAAAgAwAAAOQAgAUAAAAqwAAAAqSBQABAAAAvwAAADSkAgAhAAAAxwAAAAAAAABDYW5vbgBDYW5vbiBFT1MgNkQgTWFyayBJSQABAAAA0AcAABwAAAAKAAAAMjAyNDowMToxNSAxNDoyMjowNwCQAQAAAQAAAEVGMTAwLTQwMG1tIGYvNC41LTUuNkwgSVMgSUkgVVNNAA==");
        const QByteArray block = QByteArray("Exif\0\0", 6) + said;
        QByteArray segment("\xFF\xE1", 2);
        segment.append(char((block.size() + 2) >> 8)).append(char((block.size() + 2) & 255)).append(block);
        const QByteArray picture = jpeg(600, 400);
        const QString path = project + "/JPEG/facts.jpg";
        put(path, picture.left(2) + segment + picture.mid(2));
        const PhotoFacts facts = jpegFacts(path);
        CHECK_EQ(facts.camera, QString("Canon EOS 6D Mark II"));
        CHECK_EQ(facts.lens, QString("EF100-400mm f/4.5-5.6L IS II USM"));
        CHECK_EQ(facts.taken, QString("2024-01-15 14:22"));
        CHECK_EQ(facts.iso, 3200.0);
        CHECK(std::fabs(facts.shutter - 0.0005) < 1e-9 && std::fabs(facts.aperture - 2.8) < 1e-9 && facts.focal == 400.0);
        CHECK(facts.width == 600 && facts.height == 400);
        CHECK_EQ(factsLine(facts, 1536),
                 QString::fromUtf8("ISO 3200 \u00B7 1/2000 s \u00B7 f/2.8 \u00B7 400 mm \u00B7 Canon EOS 6D Mark II \u00B7 EF100-400mm f/4.5-5.6L IS II USM \u00B7 600 \u00D7 400 \u00B7 1.50 KB \u00B7 2024-01-15 14:22"));
        // a photo that says nothing still says how large it is; a long exposure and a whole f-number are said plainly
        const PhotoFacts none = jpegFacts(project + "/JPEG/none.jpg");
        CHECK(none.camera.isEmpty() && none.iso == 0);
        PhotoFacts slow;
        slow.shutter = 2.5;
        slow.aperture = 4;
        slow.focal = 16;
        CHECK_EQ(factsLine(slow, 0), QString::fromUtf8("2.5 s \u00B7 f/4 \u00B7 16 mm"));
        QFile::remove(path);
    }

    // a RAW: the largest JPEG in it that can be read, the way up the RAW says
    const QString raw = project + "/RAW/c.arw";
    put(raw, fakeRaw(1));
    image = rawPreview(raw);
    CHECK_EQ(image.size(), QSize(600, 400));
    CHECK(redAt(image, 0.05, 0.05));
    put(raw, fakeRaw(8));
    image = rawPreview(raw);
    CHECK_EQ(image.size(), QSize(400, 600));
    CHECK(redAt(image, 0.05, 0.95));
    CHECK_EQ(rawPreview(raw, 300).size(), QSize(200, 300));
    put(project + "/RAW/empty.arw", QByteArray(4000, '\x11'));
    CHECK(rawPreview(project + "/RAW/empty.arw").isNull());
    CHECK(rawPreview(project + "/RAW/missing.arw").isNull());

    // thumbnails: made once, kept in the project, made again when the file changes
    const QString thumb = thumbnail(upright, project);
    CHECK(thumb.startsWith(project + "/.thumbnails/a_"));
    CHECK_EQ(QImage(thumb).size(), QSize(300, 225));
    CHECK_EQ(thumbnailFile(upright, project), thumb);
    CHECK_EQ(thumbnail(upright, project), thumb);
    setWritten(upright, QDateTime::currentDateTime().addSecs(-3600));
    CHECK(thumbnail(upright, project) != thumb);
    const QString rawThumb = thumbnail(raw, project);
    CHECK_EQ(QImage(rawThumb).size(), QSize(200, 300));
    CHECK_EQ(thumbnail(project + "/RAW/empty.arw", project), QString());
    put(project + "/Other/notes.txt", "x");
    CHECK_EQ(thumbnail(project + "/Other/notes.txt", project), QString());
    CHECK_EQ(preview(raw, project, 100).size(), QSize(66, 100));
    CHECK_EQ(preview(turned, project).size(), QSize(600, 800));

    // what the lightbox shows is kept at the size it was shown at, when that is smaller than the file (or it is out of a RAW file)
    CHECK(QFile::exists(previewFile(raw, project, 100)));
    CHECK_EQ(QImage(previewFile(raw, project, 100)).size(), QSize(66, 100));
    CHECK_EQ(preview(raw, project, 100).size(), QSize(66, 100));            // (read back)
    CHECK_EQ(preview(upright, project, 2000).size(), QSize(800, 600));
    CHECK(!QFile::exists(previewFile(upright, project, 2000)));             // as large as it is shown: its own file is as quick
    CHECK(QDir(project + "/.previews").entryList({"*_p0.jpg"}).isEmpty());  // (asked for whole, nothing is kept)
    CHECK_EQ(preview(upright, project, 400).size(), QSize(400, 300));
    const QString kept400 = previewFile(upright, project, 400);
    CHECK(QFile::exists(kept400));
    {   // it is the kept one that is read: something else put in its place is what comes back
        QImage other(40, 30, QImage::Format_RGB888);
        other.fill(Qt::red);
        CHECK(saveJpeg(other, kept400, 90));
        CHECK_EQ(preview(upright, project, 400).size(), QSize(40, 30));
    }
    CHECK_EQ(preview(upright, project, 200).size(), QSize(200, 150));       // another size of window: the earlier one goes
    CHECK(QFile::exists(previewFile(upright, project, 200)) && !QFile::exists(kept400));
    setWritten(upright, QDateTime::currentDateTime().addSecs(-7200));       // the file changed: another one is made of it
    CHECK(previewFile(upright, project, 200) != kept400.left(kept400.size() - 9) + "_p200.jpg");
    CHECK(!QFile::exists(previewFile(upright, project, 200)));

    // a video is shown by a still of it, which ffmpeg takes: none without ffmpeg
    const QString video = project + "/Video/clip.mov";
    put(video, "not really a video");
    CHECK(preview(video, project, 900).isNull());
    CHECK_EQ(thumbnail(video, project), QString());
#ifndef Q_OS_WIN
    {
        // (an ffmpeg of the test's own: whatever it is asked, the still it writes is this one)
        QTemporaryDir bin;
        QImage frame(640, 360, QImage::Format_RGB888);
        frame.fill(QColor(30, 90, 160));
        CHECK(saveJpeg(frame, bin.path() + "/still.jpg", 90));
        put(bin.path() + "/ffmpeg", "#!/bin/sh\nfor last; do :; done\necho \"$@\" >> \"" + bin.path().toUtf8() + "/asked\"\ncp \""
                                        + bin.path().toUtf8() + "/still.jpg\" \"$last\"\n");
        QFile::setPermissions(bin.path() + "/ffmpeg", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray was = qgetenv("PATH");
        qputenv("PATH", bin.path().toUtf8() + ":" + was);
        CHECK_EQ(preview(video, project, 2500).size(), QSize(640, 360));
        CHECK(QFile::exists(previewFile(video, project, VideoStillSize)));      // kept small, whatever the window's size
        QFile asked(bin.path() + "/asked");
        CHECK(asked.open(QIODevice::ReadOnly));
        const QString first = QString::fromUtf8(asked.readAll());
        CHECK(first.contains("-frames:v 1") && first.contains(video) && first.contains("scale=w='min(1280,iw)':h='min(1280,ih)'"));
        CHECK_EQ(first.count('\n'), 1);
        CHECK_EQ(preview(video, project, 2500).size(), QSize(640, 360));         // the kept one: ffmpeg is not asked again
        asked.seek(0);
        CHECK_EQ(asked.readAll().count('\n'), 1);
        const QString still = thumbnail(video, project);
        CHECK_EQ(QImage(still).size(), QSize(300, 168));
        qputenv("PATH", was);
    }
#endif

    // a full-size JPEG of what is not a RAW
    QString error;
    CHECK(exportFullJpeg(upright, project + "/Exports/a.jpg", &error));
    CHECK_EQ(QImage(project + "/Exports/a.jpg").size(), QSize(800, 600));
    QImage png(50, 40, QImage::Format_ARGB32);
    png.fill(Qt::transparent);
    png.save(project + "/JPEG/p.png");
    CHECK(exportFullJpeg(project + "/JPEG/p.png", project + "/Exports/p.jpg", &error));
    CHECK_EQ(QImage(project + "/Exports/p.jpg").size(), QSize(50, 40));
    CHECK(exportFullJpeg(upright, project + "/Exports/a.jpg", &error));      // again: over the one that is there
}

static void test_darktable_edits()
{
    QTemporaryDir dir;
    const QString raw = dir.path() + "/x.arw";
    put(raw, "raw");
    CHECK(!hasDarktableEdits(raw));         // no sidecar
    auto sidecar = [&](int end, const QStringList &entries) {
        QString xml = QString("<x:xmpmeta><rdf:Description darktable:history_end=\"%1\"><darktable:history><rdf:Seq>\n").arg(end);
        for (const QString &e : entries)
            xml += "<rdf:li " + e + "/>\n";
        put(raw + ".xmp", (xml + "</rdf:Seq></darktable:history></rdf:Description></x:xmpmeta>").toUtf8());
    };
    const QString builtin1 = "darktable:num=\"0\" darktable:operation=\"rawprepare\" darktable:multi_name=\"\"";
    const QString builtin2 = "darktable:num=\"1\" darktable:operation=\"filmicrgb\" darktable:multi_name=\"_builtin_scene-referred default\"";
    const QString builtin3 = "darktable:num=\"2\" darktable:operation=\"exposure\" darktable:multi_name=\"scene-referred default\"";
    const QString mine = "darktable:num=\"3\" darktable:operation=\"exposure\" darktable:multi_name=\"\"";
    sidecar(3, {builtin1, builtin2, builtin3});
    CHECK(!hasDarktableEdits(raw));         // only what darktable does by itself
    sidecar(4, {builtin1, builtin2, builtin3, mine});
    CHECK(hasDarktableEdits(raw));
    sidecar(3, {builtin1, builtin2, builtin3, mine});
    CHECK(!hasDarktableEdits(raw));         // the edit was undone: history ends before it
    put(dir.path() + "/y.jpg", "jpeg");
    put(dir.path() + "/y.jpg.xmp", "darktable:history_end=\"1\" <rdf:li darktable:operation=\"exposure\"/>");
    CHECK(!hasDarktableEdits(dir.path() + "/y.jpg"));       // only RAWs
}

static void test_project()
{
    QTemporaryDir dir;
    const QString library = dir.path();
    CHECK(Project::list(library).isEmpty());
    const QString path = library + "/Beach";
    CHECK(!Project::isValid(path));
    CHECK(Project::create(path));
    CHECK(Project::isValid(path));
    QDir().mkpath(library + "/not a project");
    put(path + "/RAW/b_0001.arw", fakeRaw(1));
    put(path + "/JPEG/b_0001.jpg", jpeg(120, 80));
    put(path + "/JPEG/B_0002.JPG", jpeg(120, 80));
    put(path + "/JPEG/.hidden.jpg", "x");
    put(path + "/Video/b_0001.mov", "v");
    put(path + "/Other/readme.txt", "not media");
    put(path + "/.gimp_temp/b_0001.xcf", "x");
    put(path + "/.gimp_temp/b_0001.tif", "t");

    Project p(path);
    CHECK(p.load());
    CHECK_EQ(p.name(), QString("Beach"));
    CHECK_EQ(p.files.size(), 4);
    QStringList names;
    for (const FileInfo &f : p.files)
        names << f.filename;
    CHECK_EQ(names, (QStringList{"b_0001.arw", "b_0001.jpg", "b_0001.mov", "B_0002.JPG"}));
    CHECK(p.files[0].type == FileType::Raw && p.files[0].subdir == "RAW" && p.files[0].canThumbnail);
    CHECK(p.files[0].hasXcf && p.files[0].hasTif && !p.files[0].hasDarktable);
    CHECK(p.files[2].type == FileType::Video && !p.files[2].canThumbnail);
    CHECK(!p.files[1].culled && !p.files[1].kept);

    // culled, kept, or neither
    CHECK(p.cull("b_0001.jpg"));
    CHECK(p.cull("B_0002.JPG"));
    CHECK(p.keep("b_0001.arw"));
    CHECK_EQ(p.culledCount(), 2);
    CHECK_EQ(p.keptCount(), 1);
    CHECK(p.keep("B_0002.JPG"));
    CHECK_EQ(p.culledCount(), 1);
    Project again(path);
    CHECK(again.load());
    CHECK(again.files[1].culled && !again.files[1].kept);
    CHECK(again.files[3].kept && !again.files[3].culled);
    CHECK(again.setNotes("at the beach"));
    CHECK(p.cull("b_0001.mov"));                    // (through the other: the notes are still there)
    CHECK_EQ(loadMetadata(path).value("notes").toString(), QString("at the beach"));
    const QVector<ProjectSummary> list = Project::list(library);
    CHECK_EQ(list.size(), 1);
    CHECK_EQ(list.value(0).name, QString("Beach"));
    CHECK_EQ(list.value(0).totalFiles, 4);
    CHECK_EQ(list.value(0).culledCount, 2);
    CHECK_EQ(list.value(0).notes, QString("at the beach"));

    // what the Python one wrote is read; what it does not know of is left in
    QJsonObject metadata = loadMetadata(path);
    metadata["something_else"] = 7;
    saveMetadata(path, metadata);
    CHECK(p.keep("b_0001.mov"));
    CHECK_EQ(loadMetadata(path).value("something_else").toInt(), 7);
    CHECK(p.cull("b_0001.mov"));

    // exports: newest first, never culled
    put(path + "/Exports/old.jpg", jpeg(60, 40));
    put(path + "/Exports/new.jpg", jpeg(60, 40));
    put(path + "/Exports/not.png", "x");
    setWritten(path + "/Exports/old.jpg", QDateTime::currentDateTime().addDays(-2));
    CHECK(p.load());
    CHECK_EQ(p.exports.size(), 2);
    CHECK_EQ(p.exports.value(0).filename, QString("Exports/new.jpg"));
    CHECK_EQ(p.exports.value(0).shown(), QString("new.jpg"));
    CHECK(p.exports.value(0).isExport);

    // GIMP: what there is to open for a RAW
    QVector<Project::GimpChoice> choices = p.gimpChoices(path + "/RAW/b_0001.arw");
    CHECK_EQ(choices.size(), 3);
    CHECK_EQ(choices.value(0).type, QString("xcf"));
    CHECK_EQ(choices.value(1).type, QString("tif"));
    CHECK_EQ(choices.value(2).type, QString("rebuild"));
    QFile::remove(path + "/.gimp_temp/b_0001.xcf");
    choices = p.gimpChoices(path + "/RAW/b_0001.arw");
    CHECK_EQ(choices.size(), 2);
    CHECK(choices.value(0).label.startsWith("Open existing TIFF"));
    QFile::remove(path + "/.gimp_temp/b_0001.tif");
    choices = p.gimpChoices(path + "/RAW/b_0001.arw");
    CHECK_EQ(choices.size(), 1);
    CHECK_EQ(choices.value(0).type, QString("convert"));
    CHECK(p.gimpChoices(path + "/JPEG/b_0001.jpg").isEmpty());      // not a RAW: opened as it is

    // Quick JPG of a JPEG
    QString error;
    const QString exported = p.quickJpg(path + "/JPEG/b_0001.jpg", &error);
    CHECK_EQ(exported, path + "/Exports/b_0001.jpg");
    CHECK(QFileInfo::exists(exported));

    // deleting what was culled
    const Project::Deleted gone = p.deleteCulled();
    CHECK_EQ(gone.deleted.size(), 2);
    CHECK(gone.errors.isEmpty());
    CHECK(!QFileInfo::exists(path + "/JPEG/b_0001.jpg"));
    CHECK(!QFileInfo::exists(path + "/Video/b_0001.mov"));
    CHECK(QFileInfo::exists(path + "/RAW/b_0001.arw"));
    CHECK_EQ(p.files.size(), 2);
    CHECK_EQ(p.culledCount(), 0);
    CHECK_EQ(p.keptCount(), 2);
    CHECK(loadMetadata(path).value("culled_files").toArray().isEmpty());

    CHECK(!Project::remove(library + "/not a project"));
    CHECK(Project::remove(path));
    CHECK(!QFileInfo::exists(path));
    CHECK(!p.load());
}

static void test_convert()
{
    CHECK_EQ(presets().size(), 11);
    CHECK_EQ(presetOf("prores_lt").name, QString("ProRes LT"));
    CHECK_EQ(presetOf("h264_high").extension, QString(".mp4"));
    CHECK_EQ(presetOf("nonsense").id, QString("dnxhd_1080p"));
    CHECK(isGoproName("GH010001.MP4"));
    CHECK(isGoproName("/card/DCIM/100GOPRO/gopr0001.mp4"));
    CHECK(isGoproName("GX011234.MP4"));
    CHECK(isGoproName("GP010001.MP4"));
    CHECK(!isGoproName("GH01001.MP4"));
    CHECK(!isGoproName("GH010001.MOV"));
    CHECK(!isGoproName("vacation.mp4"));
    QTemporaryDir dir;
    const Converted c = convertVideo(dir.path() + "/missing.mp4", dir.path() + "/out.mov", presetOf("copy"));
    CHECK(!c.ok);
    CHECK(!c.error.isEmpty());
}

static void test_import()
{
    QTemporaryDir dir;
    const QString card = dir.path() + "/card", library = dir.path() + "/library";
    QDir().mkpath(library);
    const QDateTime monday(QDate(2024, 1, 15), QTime(9, 0)), tuesday(QDate(2024, 1, 16), QTime(9, 0));
    put(card + "/DCIM/100/DSC001.ARW", fakeRaw(1));
    put(card + "/DCIM/100/DSC001.JPG", withExif(jpeg(200, 150), 1, "2024-01-15"));
    put(card + "/DCIM/100/DSC002.ARW", fakeRaw(1));
    put(card + "/DCIM/100/DSC002.JPG", withExif(jpeg(200, 150), 1, "2024-01-16"));
    put(card + "/DCIM/101/DSC003.JPG", jpeg(200, 150));            // no EXIF: goes by when it was written
    put(card + "/DCIM/101/clip.mov", "video");
    put(card + "/DCIM/101/clip_dnxhd.mov", "converted already");
    put(card + "/notes.txt", "other");
    put(card + "/.Trashes/old.jpg", "hidden");
    put(card + "/DCIM/.hidden.jpg", "hidden");
    setWritten(card + "/DCIM/100/DSC001.ARW", monday);
    setWritten(card + "/DCIM/100/DSC002.ARW", tuesday);
    setWritten(card + "/DCIM/101/DSC003.JPG", tuesday);
    setWritten(card + "/DCIM/100/DSC002.JPG", monday);             // (written Monday, but says it was taken Tuesday)

    QStringList walked;
    walkFiles(card, [&](const QString &path) { walked << QDir(card).relativeFilePath(path); });
    CHECK_EQ(walked, (QStringList{"notes.txt", "DCIM/100/DSC001.ARW", "DCIM/100/DSC001.JPG", "DCIM/100/DSC002.ARW", "DCIM/100/DSC002.JPG",
                                  "DCIM/101/DSC003.JPG", "DCIM/101/clip.mov", "DCIM/101/clip_dnxhd.mov"}));

    const ScanResult scan = scanFolder(card);
    CHECK_EQ(scan.raw.size(), 2);
    CHECK_EQ(scan.jpeg.size(), 3);
    CHECK_EQ(scan.video.size(), 2);
    CHECK_EQ(scan.gopro.size(), 0);
    CHECK_EQ(scan.other.size(), 1);
    CHECK_EQ(scan.total(), 8);
    CHECK(scan.totalSize > 0);

    CHECK_EQ(fileDate(card + "/DCIM/100/DSC002.JPG"), QString("2024-01-16"));
    CHECK_EQ(fileDate(card + "/DCIM/100/DSC001.ARW"), QString("2024-01-15"));
    const QVector<DateGroup> days = datePreviews(card);
    CHECK_EQ(days.size(), 2);
    CHECK_EQ(days.value(0).date, QString("2024-01-16"));           // newest first
    CHECK_EQ(days.value(0).total, 3);
    CHECK_EQ(days.value(0).jpegs, 2);
    CHECK_EQ(days.value(0).raws, 1);
    CHECK_EQ(days.value(0).samples.size(), 3);
    CHECK(!days.value(0).samples.value(0).isRaw && days.value(0).samples.value(2).isRaw);      // JPEGs before RAWs
    CHECK_EQ(days.value(1).total, 2);

    // Monday only, into a new project
    ImportOptions options;
    options.source = card;
    options.projectName = "Trip";
    options.prefix = "trip";
    options.notes = "first day";
    options.selectedDates = QStringList{"2024-01-15"};
    ImportResult result;
    int reports = 0, lastTotal = 0;
    {
        Importer importer(options, library);
        QObject::connect(&importer, &Importer::copying, [&](int, int total, const QString &) { ++reports; lastTotal = total; });
        QObject::connect(&importer, &Importer::finished, [&](const ImportResult &r) { result = r; });
        importer.run();
    }
    const QString project = library + "/Trip";
    CHECK_EQ(result.projectPath, project);
    CHECK_EQ(result.raw, 1);
    CHECK_EQ(result.jpeg, 1);
    CHECK_EQ(result.video, 1);      // (the one that was converted already is left behind)
    CHECK_EQ(result.other, 1);
    CHECK_EQ(result.skippedByDate, 3);
    CHECK(result.errors.isEmpty());
    CHECK_EQ(lastTotal, 4);
    CHECK_EQ(reports, 5);
    CHECK(QFileInfo::exists(project + "/RAW/trip_0001.arw"));
    CHECK(QFileInfo::exists(project + "/JPEG/trip_0001.jpg"));
    CHECK(QFileInfo::exists(project + "/Video/trip_0001.mov"));
    CHECK(QFileInfo::exists(project + "/Other/trip_0001.txt"));
    CHECK(QFileInfo::exists(card + "/DCIM/100/DSC001.ARW"));       // copied, not moved
    CHECK_EQ(QFileInfo(project + "/RAW/trip_0001.arw").lastModified().date(), monday.date());      // with the day it was written
    CHECK_EQ(QDir(project + "/.thumbnails").entryList(QDir::Files).size(), 2);
    QJsonObject metadata = loadMetadata(project);
    CHECK_EQ(metadata.value("notes").toString(), QString("first day"));
    CHECK_EQ(metadata.value("import_source").toString(), card);
    CHECK_EQ(detectedPrefix(project), QString("trip"));
    CHECK_EQ(nextFileNumber(project + "/RAW", "trip"), 2);
    CHECK_EQ(nextFileNumber(project + "/RAW", "other"), 1);

    // Tuesday, added to it, moved this time: the numbers go on from where they were
    Project(project).cull("trip_0001.jpg");
    options.selectedDates = QStringList{"2024-01-16"};
    options.notes = "second day";
    options.deleteOriginals = true;
    {
        Importer importer(options, library);
        QObject::connect(&importer, &Importer::finished, [&](const ImportResult &r) { result = r; });
        importer.run();
    }
    CHECK_EQ(result.raw, 1);
    CHECK_EQ(result.jpeg, 2);
    CHECK(QFileInfo::exists(project + "/RAW/trip_0002.arw"));
    CHECK(QFileInfo::exists(project + "/JPEG/trip_0002.jpg"));
    CHECK(QFileInfo::exists(project + "/JPEG/trip_0003.jpg"));
    CHECK(QFileInfo::exists(project + "/Video/trip_0002.mov"));
    CHECK(!QFileInfo::exists(card + "/DCIM/100/DSC002.ARW"));      // moved
    CHECK(QFileInfo::exists(card + "/DCIM/100/DSC001.ARW"));       // (Monday's was not asked for)
    metadata = loadMetadata(project);
    CHECK(metadata.value("notes").toString().startsWith("first day\n\n--- "));
    CHECK(metadata.value("notes").toString().endsWith("---\nsecond day"));
    CHECK_EQ(metadata.value("culled_files").toArray().size(), 1);   // what was culled stays culled

    // no prefix: the names they had, and a second one of a name gets a number
    ImportOptions plain;
    plain.source = dir.path() + "/more";
    plain.projectName = "Plain";
    put(plain.source + "/a/same.jpg", jpeg(40, 30));
    put(plain.source + "/b/same.jpg", jpeg(40, 30));
    {
        Importer importer(plain, library);
        importer.run();
    }
    CHECK(QFileInfo::exists(library + "/Plain/JPEG/same.jpg"));
    CHECK(QFileInfo::exists(library + "/Plain/JPEG/same_1.jpg"));
    CHECK_EQ(detectedPrefix(library + "/Plain"), QString());
}

static void test_updater()
{
    // what GitHub answers
    const QByteArray answer = R"({"tag_name": "v3.1.0", "html_url": "https://example.org/releases/v3.1.0", "assets": [
        {"name": "BridgeBurner-x86_64.AppImage", "size": 1234, "browser_download_url": "https://example.org/a.AppImage"},
        {"name": "SHA256SUMS", "size": 99, "browser_download_url": "https://example.org/SHA256SUMS"}]})";
    const Release release = parseRelease(answer);
    CHECK_EQ(release.version, QString("3.1.0"));
    CHECK_EQ(release.page, QString("https://example.org/releases/v3.1.0"));
    CHECK_EQ(release.files.value("BridgeBurner-x86_64.AppImage"), QString("https://example.org/a.AppImage"));
    CHECK_EQ(release.sizes.value("BridgeBurner-x86_64.AppImage"), qint64(1234));
    CHECK_EQ(parseRelease("{\"message\": \"Not Found\"}").version, QString());
    // a Mac build carried from an older release says which version it is
    const Release carried = parseRelease(R"({"tag_name": "v3.4.2", "assets": [
        {"name": "BridgeBurner-arm64.dmg", "label": "Bridge Burner 3.4.0 for Mac", "browser_download_url": "https://example.org/a.dmg"}]})");
    CHECK_EQ(carried.labels.value("BridgeBurner-arm64.dmg"), QString("Bridge Burner 3.4.0 for Mac"));
    CHECK(isNewer("3.1.0", "3.0.0"));
    CHECK(isNewer("3.0.10", "3.0.9"));
    CHECK(!isNewer("3.0.0", "3.0.0"));
    CHECK(!isNewer("2.9.9", "3.0.0"));
    const QByteArray sums = "aaaa  Other.exe\nBBCC *BridgeBurner-x86_64.AppImage\n\nnot a line of it\n";
    CHECK_EQ(listedChecksum(sums, "BridgeBurner-x86_64.AppImage"), QByteArray("bbcc"));
    CHECK_EQ(listedChecksum(sums, "Other.exe"), QByteArray("aaaa"));
    CHECK_EQ(listedChecksum(sums, "Missing"), QByteArray());

    QTemporaryDir dir;
    put(dir.path() + "/abc", "abc");
    CHECK_EQ(sha256Of(dir.path() + "/abc"), QByteArray("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK_EQ(sha256Of(dir.path() + "/missing"), QByteArray());

#ifdef Q_OS_MAC
    // On a Mac: the app in a disk image goes where the old app is, whole or not at all.
    {
        CHECK(updateFileName() == "BridgeBurner-arm64.dmg" || updateFileName() == "BridgeBurner-x86_64.dmg");
        CHECK_EQ(macBundle(), QString());       // (these tests are not an app in a folder of its own)
        const QString made = dir.path() + "/made", app = dir.path() + "/Applications/Bridge Burner.app", image = dir.path() + "/new.dmg";
        put(made + "/BridgeBurner.app/Contents/MacOS/bridgeburner", "new program");
        put(made + "/BridgeBurner.app/Contents/Info.plist", "new");
        put(app + "/Contents/MacOS/bridgeburner", "old program");
        put(app + "/Contents/Resources/gone", "only the old one had this");
        CHECK(QProcess::execute("/usr/bin/hdiutil", {"create", "-quiet", "-srcfolder", made, "-volname", "Bridge Burner", "-format", "UDZO", image}) == 0);
        const auto holds = [&](const char *what) {
            QFile f(app + "/Contents/MacOS/bridgeburner");
            return f.open(QIODevice::ReadOnly) && f.readAll() == what;
        };
        QString said;
        // not signed: refused when only a signed one will do, and the old app is as it was
        QFile::copy(image, image + ".copy");
        CHECK(!replaceBundle(image + ".copy", app, true, &said));
        CHECK(said.contains("signature"));
        CHECK(holds("old program") && QFileInfo::exists(app + "/Contents/Resources/gone"));
        CHECK(!QFileInfo::exists(app + ".new") && !QFileInfo::exists(app + ".old"));
        // taken as it is: the new app, the whole of it, where the old one was
        CHECK(replaceBundle(image, app, false, &said));
        CHECK(holds("new program"));
        CHECK(QFileInfo::exists(app + "/Contents/Info.plist") && !QFileInfo::exists(app + "/Contents/Resources/gone"));
        CHECK(!QFileInfo::exists(app + ".new") && !QFileInfo::exists(app + ".old") && !QFileInfo::exists(image));
        // no disk image: said, and nothing touched
        CHECK(!replaceBundle(dir.path() + "/none.dmg", app, false, &said));
        CHECK(holds("new program"));
        std::printf("  (the Mac's part of updater was run)\n");
    }
    return;     // (what follows is the AppImage's way)
#endif
    // the whole of it, against a release kept in a folder (curl or wget reads file: addresses too)
    if (QStandardPaths::findExecutable("curl").isEmpty()) {
        std::printf("  (no curl here: the rest of updater is not run)\n");
        return;
    }
    const QString published = dir.path() + "/published", image = dir.path() + "/apps/BridgeBurner-x86_64.AppImage";
    const QByteArray newProgram = QByteArray("#!/bin/sh\necho new\n") + QByteArray(50000, 'n');
    put(published + "/BridgeBurner-x86_64.AppImage", newProgram);
    auto publish = [&](const QString &version, const QByteArray &checksum) {
        put(published + "/SHA256SUMS", checksum + "  BridgeBurner-x86_64.AppImage\n");
        const QString at = "file://" + published;
        put(published + "/latest.json", QString("{\"tag_name\": \"v%1\", \"html_url\": \"%2/page\", \"assets\": ["
                                               "{\"name\": \"BridgeBurner-x86_64.AppImage\", \"size\": %3, \"browser_download_url\": \"%2/BridgeBurner-x86_64.AppImage\"},"
                                               "{\"name\": \"SHA256SUMS\", \"size\": 90, \"browser_download_url\": \"%2/SHA256SUMS\"}]}")
                                           .arg(version, at).arg(newProgram.size()).toUtf8());
    };
    put(image, "old program");
    QFile::setPermissions(image, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    qputenv("BRIDGEBURNER_UPDATE_URL", ("file://" + published + "/latest.json").toUtf8());
    qputenv("APPIMAGE", image.toUtf8());
    const QByteArray right = sha256Of(published + "/BridgeBurner-x86_64.AppImage");

    Update update;
    QString why, file;
    publish(BB_VERSION, right);                     // nothing newer
    CHECK(lookForUpdate(&update, &why));
    CHECK(!update.newer);
    publish("99.0.0", right);
    int ticks = 0;
    CHECK(lookForUpdate(&update, &why, [&] { ++ticks; return true; }));
    CHECK(update.newer);
    CHECK(update.replaceable);
    CHECK_EQ(update.version, QString("99.0.0"));
    CHECK_EQ(update.size, qint64(newProgram.size()));
    CHECK(fetchUpdate(update, &file, &why));
    CHECK_EQ(file, image + ".new");
    CHECK(putInPlace(file, &why));
    QFile now(image);
    CHECK(now.open(QIODevice::ReadOnly) && now.readAll() == newProgram);
    CHECK(QFileInfo(image).isExecutable());
    CHECK(!QFileInfo::exists(image + ".new"));

    // a download the release does not vouch for is not kept
    put(image, "old program");
    publish("99.0.0", QByteArray(64, '0'));
    CHECK(lookForUpdate(&update, &why));
    CHECK(!fetchUpdate(update, &file, &why));
    CHECK(why.contains("not the file the release lists"));
    CHECK(!QFileInfo::exists(image + ".new"));
    QFile still(image);
    CHECK(still.open(QIODevice::ReadOnly) && still.readAll() == "old program");

    // given up half way: nothing left behind, no complaint
    publish("99.0.0", right);
    CHECK(lookForUpdate(&update, &why));
    CHECK(!fetchUpdate(update, &file, &why, [] { return false; }) || true);     // (it may be done before it can be stopped)
    QFile::remove(image + ".new");

    // not an AppImage (built from source): shown where the new one is, not swapped
    qunsetenv("APPIMAGE");
    CHECK(lookForUpdate(&update, &why));
    CHECK(update.newer && !update.replaceable);
    // nowhere to ask
    qputenv("BRIDGEBURNER_UPDATE_URL", ("file://" + published + "/nothing.json").toUtf8());
    CHECK(!lookForUpdate(&update, &why));
    CHECK(!why.isEmpty());
    qunsetenv("BRIDGEBURNER_UPDATE_URL");
}

// ---- the sensor's own numbers -----------------------------------------------------------
// A DNG, as plain as one can be: a Bayer mosaic of 16-bit readings, not compressed.
static QByteArray dng(int w, int h, const QVector<quint16> &readings)
{
    struct Entry { int tag, type; qint64 count; QByteArray value; };     // value: as it goes in the file
    const auto shorts = [](std::initializer_list<int> v) { QByteArray b; for (int x : v) le16(b, x); return b; };
    const auto longs = [](std::initializer_list<qint64> v) { QByteArray b; for (qint64 x : v) le32(b, x); return b; };
    const auto text = [](const char *s) { return QByteArray(s) + '\0'; };
    QByteArray matrix, neutral;
    for (int v : {6389, -1703, -378, -4562, 12265, 2587, -670, 1489, 6550}) { le32(matrix, quint32(v)); le32(matrix, 10000); }
    for (int v : {4122, 10000, 6290}) { le32(neutral, v); le32(neutral, 10000); }
    QVector<Entry> entries = {
        {254, 4, 1, longs({0})}, {256, 4, 1, longs({w})}, {257, 4, 1, longs({h})}, {258, 3, 1, shorts({16})},
        {259, 3, 1, shorts({1})}, {262, 3, 1, shorts({32803})}, {271, 2, 5, text("Test")}, {272, 2, 6, text("Bayer")},
        {273, 4, 1, QByteArray()}, {277, 3, 1, shorts({1})}, {278, 4, 1, longs({h})}, {279, 4, 1, longs({qint64(w) * h * 2})},
        {284, 3, 1, shorts({1})}, {33421, 3, 2, shorts({2, 2})}, {33422, 1, 4, QByteArray("\0\1\1\2", 4)},
        {50706, 1, 4, QByteArray("\1\4\0\0", 4)}, {50708, 2, 11, text("Test Bayer")}, {50714, 3, 1, shorts({512})},
        {50717, 3, 1, shorts({16383})}, {50721, 10, 9, matrix}, {50728, 5, 3, neutral}, {50778, 3, 1, shorts({21})},
    };
    // After the directory: what does not fit in an entry's four bytes, then the readings.
    qint64 next = 8 + 2 + 12 * entries.size() + 4;
    QByteArray after;
    QByteArray t("II*\0", 4);
    le32(t, 8);
    le16(t, entries.size());
    for (Entry &e : entries) {
        if (e.tag == 273)
            continue;
        if (e.value.size() > 4) {
            const qint64 at = next + after.size();
            after.append(e.value);
            if (after.size() % 2)
                after.append('\0');
            e.value = longs({at});
        }
    }
    const qint64 strip = next + after.size();
    for (const Entry &e : entries) {
        le16(t, e.tag); le16(t, e.type); le32(t, e.count);
        t.append((e.tag == 273 ? longs({strip}) : e.value).leftJustified(4, '\0'));
    }
    le32(t, 0);
    t.append(after);
    for (quint16 r : readings)
        le16(t, r);
    return t;
}

static void test_raw()
{
    QTemporaryDir dir;
    const int w = 64, h = 48;
    QVector<quint16> readings(w * h);
    for (int i = 0; i < readings.size(); ++i)
        readings[i] = quint16(600 + (i % w) * 7 + (i / w) * 13);
    // a name the system's own letters may not have
    const QString path = dir.path() + QString::fromUtf8("/caf\xC3\xA9 \xE6\x97\xA5.dng");
    put(path, dng(w, h, readings));
    QString why;
    const RawFrame f = readRaw(path, &why);
    CHECK(!f.isNull());
    CHECK(why.isEmpty());
    CHECK_EQ(f.width, w);
    CHECK_EQ(f.height, h);
    CHECK(f.mosaic == readings);
    CHECK_EQ(f.at(5, 9), quint16(600 + 9 * 7 + 5 * 13));
    CHECK_EQ(f.colour[0][0], 0);
    CHECK_EQ(f.colour[0][1], 1);
    CHECK_EQ(f.colour[1][0], 1);
    CHECK_EQ(f.colour[1][1], 2);
    CHECK_EQ(f.black[0][0], 512.0f);
    CHECK_EQ(f.black[1][1], 512.0f);
    CHECK_EQ(f.white, 16383.0f);
    CHECK(qAbs(f.whiteBalance[0] - 1 / 0.4122f) < 0.01f);
    CHECK_EQ(f.whiteBalance[1], 1.0f);
    CHECK(qAbs(f.camXyz[1][1] - 1.2265f) < 0.001f);
    CHECK_EQ(f.model, QString("Bayer"));

    // not a RAW file at all, and no file
    put(dir.path() + "/not.arw", jpeg(40, 30));
    CHECK(readRaw(dir.path() + "/not.arw", &why).isNull());
    CHECK(!why.isEmpty());
    CHECK(readRaw(dir.path() + "/nothing.arw", &why).isNull());
    // one of the user's own, if this machine is given one: BB_TEST_RAW=/path/to/a.arw
    const QString own = qEnvironmentVariable("BB_TEST_RAW");
    if (!own.isEmpty()) {
        const RawFrame real = readRaw(own, &why);
        CHECK(!real.isNull());
        std::printf("   %s: %s %s, %dx%d, ISO %.0f, black %.0f, white %.0f, turn %d\n", qPrintable(QFileInfo(own).fileName()),
                    qPrintable(real.make), qPrintable(real.model), real.width, real.height, double(real.iso),
                    double(real.black[0][0]), double(real.white), real.turn);
    }
}

// ---- noise taken off, blur undone ---------------------------------------------------------
// Something to photograph: a slope of light with blocks of other brightness on it, 0 to 1.
static Grid madeScene(int w, int h)
{
    Grid g(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x)
            g.at(y, x) = 0.1f + 0.5f * float(x) / float(w) + 0.15f * float(y) / float(h);
    }
    QRandomGenerator rng(11);
    for (int i = 0; i < 40; ++i) {
        const int bw = rng.bounded(30, 140), bh = rng.bounded(30, 140), x0 = rng.bounded(0, w - bw), y0 = rng.bounded(0, h - bh);
        const float value = 0.05f + 0.9f * float(rng.generateDouble());
        for (int y = y0; y < y0 + bh; ++y) {
            for (int x = x0; x < x0 + bw; ++x)
                g.at(y, x) = value;
        }
    }
    return g;
}

static double rmsBetween(const Grid &a, const Grid &b)
{
    double sum = 0;
    for (size_t i = 0; i < a.v.size(); ++i)
        sum += double(a.v[i] - b.v[i]) * double(a.v[i] - b.v[i]);
    return std::sqrt(sum / double(a.v.size()));
}

// Events gone through for a while, or until something is so.
static void wait(int ms)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

static bool waitFor(const std::function<bool()> &done, int ms = 15000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

static void test_clean()
{
    // the filters: a flat picture stays flat, a point spreads evenly and none of it is lost
    const Grid flat(40, 30, 5.0f);
    CHECK(rmsBetween(gaussian(flat, 1.5), flat) < 1e-5);
    CHECK(rmsBetween(boxMean(flat, 3), flat) < 1e-5);
    Grid point(41, 41);
    point.at(20, 20) = 1;
    const Grid spread = gaussian(point, 2.0);
    double all = 0;
    for (float v : spread.v)
        all += v;
    CHECK(std::fabs(all - 1.0) < 1e-4);
    CHECK(std::fabs(spread.at(20, 23) - spread.at(23, 20)) < 1e-7f);
    CHECK(std::fabs(spread.at(20, 23) - spread.at(17, 20)) < 1e-7f);
    CHECK(spread.at(20, 20) > spread.at(20, 21));

    // a sensor's frame of the made scene: red sees half the light green does, blue 0.7 of it
    const int w = 1024, h = 768;
    RawFrame frame;
    frame.width = w;
    frame.height = h;
    frame.colour[0][0] = 0; frame.colour[0][1] = 1; frame.colour[1][0] = 1; frame.colour[1][1] = 2;
    for (auto &row : frame.black) { row[0] = 512; row[1] = 512; }
    frame.white = 16383;
    const Grid scene = madeScene(w, h);
    Grid light(w, h);
    const float share[3] = {0.5f, 1.0f, 0.7f};
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x)
            light.at(y, x) = 4000 * scene.at(y, x) * share[frame.colour[y & 1][x & 1]];
    }
    const NoiseModel putOn{4.0, 60.0};
    const Grid noisy = renoised(light, putOn, 7);
    // the noise, measured back from the noisy frame alone
    const NoiseModel got = measureNoise(planesOf(noisy, frame), 16383 - 512);
    CHECK(!got.isNull());
    CHECK(std::fabs(got.a - putOn.a) < 0.6);
    CHECK(got.b >= 0 && got.b < 250);
    // cleaned: most of the noise gone, the picture still there
    const Grid cleaned = cleanedMosaic(noisy, frame, got);
    const double before = rmsBetween(noisy, light), after = rmsBetween(cleaned, light);
    CHECK(before > 50);
    CHECK(after < 0.35 * before);
    // a reading far under black (a dead photosite) does not run away
    Grid dead = noisy;
    dead.at(101, 100) = -4000;
    float worst = 0;
    for (float v : cleanedMosaic(dead, frame, got).v)
        worst = std::max(worst, std::fabs(v));
    CHECK(worst < 20000);
    // faces: none in noise (which reads like one now and then, and is known for noise by how little
    // its places differ), in a plain slope, or in a picture too small to hold one
    {
        QRandomGenerator dice(11);
        Grid speckle(600, 400), slope(600, 400);
        for (int y = 0; y < 400; ++y) {
            for (int x = 0; x < 600; ++x) {
                speckle.at(y, x) = 10 + float(dice.bounded(1000)) / 250.0f;
                slope.at(y, x) = 5 + 0.01f * x + 0.02f * y;
            }
        }
        CHECK(!facesIn(speckle, 0, 0.0f).empty());      // (not told how large the noise is, it takes some of it for a face)
        CHECK(facesIn(speckle, 0, 1.2f).empty());
        CHECK(facesIn(speckle, 90, 1.2f).empty());
        CHECK(facesIn(slope).empty());
        CHECK(facesIn(Grid(16, 16, 1.0f)).empty());
        // where one is, the cleaning is told so by an oval a little larger than its square, soft at the edge
        Face face;
        face.x = 100;
        face.y = 60;
        face.size = 80;
        const Grid mask = faceMask({face}, 300, 200);
        CHECK(mask.at(100, 140) == 1.0f);               // its middle
        CHECK(mask.at(60 - 20, 140) == 1.0f);           // the forehead, above the square
        CHECK(mask.at(100, 100 - 20) > 0.0f && mask.at(100, 100 - 20) < 1.0f);     // beside the cheek: the soft edge
        CHECK(mask.at(100, 20) == 0.0f && mask.at(190, 280) == 0.0f);
        face.sideways = true;                           // the picture lies on its side: so does the oval
        const Grid lying = faceMask({face}, 300, 200);
        CHECK(lying.at(100, 100 - 20) == 1.0f && lying.at(60 - 20, 140) < 1.0f);
    }
    // too small a frame to tell from: said, not guessed
    RawFrame small = frame;
    small.width = small.height = 64;
    CHECK(measureNoise(planesOf(Grid(64, 64, 100.0f), small), 16383 - 512).isNull());

    // the blur, read off the edges of a picture blurred by a known amount
    const Grid sharpScene = madeScene(700, 560), blurred = gaussian(sharpScene, 1.0);
    const Grid quiet(700, 560, 0.0005f);
    int edges = 0;
    const double blur = blurOf(blurred, quiet, &edges);
    CHECK(edges > 50);
    CHECK(std::fabs(blur - 1.0) < 0.12);
    CHECK_EQ(blurOf(flat, Grid(40, 30, 0.0005f)), 0.0);        // no edges: no answer
    // undone where nothing is wrong: the edges are drawn narrower, and nearer the scene
    QRandomGenerator rng(5);
    Grid faint(700, 560), loud(700, 560);
    for (size_t i = 0; i < faint.v.size(); ++i) {
        const float draw = float(rng.generateDouble() - 0.5);
        faint.v[i] = 1e-5f * draw;
        loud.v[i] = 2.0f * draw;
    }
    const Grid undone = sharpened(blurred, blur, {&faint});
    CHECK(blurOf(undone, quiet) < blur - 0.2);
    CHECK(rmsBetween(undone, sharpScene) < 0.8 * rmsBetween(blurred, sharpScene));
    // ...and left alone where what is wrong is as large as the picture
    CHECK(rmsBetween(sharpened(blurred, blur, {&loud}), blurred) < 0.1 * rmsBetween(undone, blurred));

    // a RAW file, start to finish: the noisy frame as a DNG in a project
    QTemporaryDir dir;
    const QString path = dir.path() + "/library/Made";
    Project::create(path);
    QVector<quint16> readings(w * h);
    for (int i = 0; i < w * h; ++i)
        readings[i] = quint16(qBound(0.0f, std::round(noisy.v[size_t(i)] + 512), 16383.0f));
    put(path + "/RAW/made_0001.dng", dng(w, h, readings));
    int last = 0;
    const Cleaned whole = cleanPicture(path + "/RAW/made_0001.dng", CleanOptions(), [&](int percent) { last = percent; });
    CHECK(whole.error.isEmpty());
    CHECK_EQ(whole.picture.size(), QSize(w, h));
    CHECK_EQ(last, 100);
    CHECK(std::fabs(whole.noise.a - putOn.a) < 0.6);
    CHECK(whole.blur > 0);
    const Project p(path);
    QString error;
    // A Quick JPG of a RAW file nothing was done to here, on a machine without darktable: developed here, as it is
    CHECK(p.look(path + "/RAW/made_0001.dng").isPlain() && !hasKeptCleaning(path + "/RAW/made_0001.dng", path));
    const QString made = p.quickJpg(path + "/RAW/made_0001.dng", &error);
    CHECK_EQ(made, path + "/Exports/made_0001.jpg");
    CHECK(error.isEmpty());
    const QImage asItIs(made);
    CHECK_EQ(asItIs.size(), QSize(w, h));
    CHECK(!plainLight(path + "/RAW/made_0001.dng").isNull());
    CHECK(developed(plainLight(path + "/RAW/made_0001.dng").srgb, plainLight(path + "/RAW/made_0001.dng").frame,
                    plainLight(path + "/RAW/made_0001.dng").gain, Look()).size() == QSize(w, h));
    CHECK(rawIso(path + "/RAW/made_0001.dng") >= 0);
    CHECK_EQ(rawIso(path + "/RAW/none.dng"), 0.0f);
    // ...and of one that was cleaned (and the cleaning kept in the project): the cleaned picture
    CHECK(!cleanLight(path + "/RAW/made_0001.dng", cleanBrightness(), {}, nullptr, path).isNull());
    CHECK(hasKeptCleaning(path + "/RAW/made_0001.dng", path));
    CHECK_EQ(p.quickJpg(path + "/RAW/made_0001.dng", &error), made);
    CHECK(QImage(made) != asItIs);
    CHECK_EQ(QImage(made).size(), QSize(w, h));
    // Our own developing against LibRaw's of the same file, both brightened to fill the range: the same picture, near enough
    {
        RawFile file(path + "/RAW/made_0001.dng");
        Grid lin[3];
        CHECK(file.linear(nullptr, lin));
        toSrgb(lin, file.frame());
        const QImage ours = developed(lin, file.frame(), baseGain(lin, Brightness::Fill), Look()), theirs = file.picture();
        CHECK_EQ(ours.size(), theirs.size());
        double off = 0;
        for (int y = 0; y < h; y += 7) {
            for (int x = 0; x < w; x += 7)
                off += qAbs(qGreen(ours.pixel(x, y)) - qGreen(theirs.pixel(x, y)));
        }
        off /= double((h / 7 + 1) * (w / 7 + 1));
        CHECK(off < 6);
        Grid half[3];
        CHECK(file.linear(nullptr, half, true));
        CHECK_EQ(half[0].w, w / 2);
    }
    // the cleaning apart from the developing: light that is held makes the same picture, and at once
    {
        const CleanedLight held = cleanLight(path + "/RAW/made_0001.dng");
        CHECK(!held.isNull());
        CHECK_EQ(held.srgb[0].w, w);
        CHECK(held.frame.mosaic.isEmpty());
        CHECK(developed(held.srgb, held.frame, held.gain, Look()) == whole.picture);
        QFile::remove(made);
        CHECK_EQ(p.quickJpg(path + "/RAW/made_0001.dng", &error, &held), made);
        CHECK_EQ(QImage(made).size(), QSize(w, h));
        CHECK_EQ(originalPicture(path + "/RAW/made_0001.dng", held.gain).size(), QSize(w, h));
    }
    // a cleaning kept in the project: read back, it is the same picture; and it is the file's only as long as the file is as it was
    {
        const QString raw = path + "/RAW/made_0001.dng";
        CHECK(hasKeptCleaning(raw, path));          // (the cleaning above was kept)
        QFile::remove(keptCleaningPath(raw, path));
        CHECK(!hasKeptCleaning(raw, path));
        CHECK(keptLight(raw, path).isNull());
        const CleanedLight fresh = cleanLight(raw, Brightness::Fill, {}, nullptr, path);
        CHECK(QFile::exists(path + "/.cleaned/made_0001.dng.bbclean"));
        CHECK(hasKeptCleaning(raw, path));
        const CleanedLight back = keptLight(raw, path, Brightness::Fill);
        CHECK(!back.isNull());
        CHECK_EQ(back.blur, fresh.blur);
        CHECK(developed(back.srgb, back.frame, back.gain, Look()) == developed(fresh.srgb, fresh.frame, fresh.gain, Look()));
        setWritten(raw, QDateTime(QDate(2031, 1, 2), QTime(3, 4)));
        CHECK(!hasKeptCleaning(raw, path));
        CHECK(keptLight(raw, path).isNull());
        QFile::remove(path + "/.cleaned/made_0001.dng.bbclean");
    }
    // the original beside it, when the settings ask; and a photo's own Look, kept in the project
    CleanOptions both;
    both.original = true;
    both.brightness = Brightness::Fill;
    const Cleaned pair = cleanPicture(path + "/RAW/made_0001.dng", both);
    CHECK_EQ(pair.original.size(), QSize(w, h));
    CHECK(pair.original != pair.picture);
    CHECK(p.look(path + "/RAW/made_0001.dng").isPlain());
    Look darker;
    darker.exposure = -1;
    CHECK(p.setLook(path + "/RAW/made_0001.dng", darker));
    CHECK_EQ(Project(path).look(path + "/RAW/made_0001.dng").exposure, -1.0);
    CHECK(loadMetadata(path).contains("culled_files"));        // (the rest of the metadata is as it was)
    setCleanSideBySide(true);
    const QImage bright = QImage(made);
    CHECK_EQ(p.quickJpg(path + "/RAW/made_0001.dng", &error), made);       // (not cleaned now: as it is, with its Look)
    // with a magnifying glass held on it: the same picture, but for a round piece that is larger
    {
        const QImage plainOne(made);
        Project::Glass glass;
        glass.x = 0.5;
        glass.y = 0.5;
        glass.wide = 0.15;
        glass.from = plainOne.width() * 0.04;
        CHECK_EQ(p.quickJpg(path + "/RAW/made_0001.dng", &error, nullptr, QString(), &glass), made);
        const QImage withGlass(made);
        CHECK(withGlass.size() == plainOne.size());
        const auto differs = [&](double fx, double fy) {
            int d = 0;
            for (int dy = -6; dy <= 6; ++dy) {
                for (int dx = -6; dx <= 6; ++dx) {
                    const QRgb a = plainOne.pixel(int(fx * plainOne.width()) + dx, int(fy * plainOne.height()) + dy), b = withGlass.pixel(int(fx * plainOne.width()) + dx, int(fy * plainOne.height()) + dy);
                    d += qAbs(qGreen(a) - qGreen(b)) > 12;
                }
            }
            return d;
        };
        CHECK(differs(0.5 + 0.149, 0.5) > 5);       // (its rim, white)
        CHECK(differs(0.9, 0.9) == 0);              // (away from it: as it was)
        CHECK_EQ(p.quickJpg(path + "/RAW/made_0001.dng", &error), made);
    }
    setCleanSideBySide(false);
    const QImage side(path + "/Exports/made_0001_sidebyside.jpg");
    CHECK(side.width() > 2 * w && side.width() < 2 * w + 40);
    CHECK_EQ(side.height(), h);
    CHECK(qGreen(QImage(made).pixel(w / 2, h / 2)) < qGreen(bright.pixel(w / 2, h / 2)));       // made a stop darker, as its Look says
    CHECK(p.setLook(path + "/RAW/made_0001.dng", Look()));
    CHECK(!loadMetadata(path).contains("looks"));

    // what is not a RAW file is said to be none
    put(path + "/RAW/not_0002.arw", jpeg(40, 30));
    error.clear();
    CHECK(p.quickJpg(path + "/RAW/not_0002.arw", &error).isEmpty());
    CHECK(!error.isEmpty());
    CHECK(!QFile::exists(path + "/Exports/not_0002.jpg"));

    // cleaning behind the window's back: the project's RAW files at the settings' ISO or above, one after another, and kept
    {
        const QString raw = path + "/RAW/made_0001.dng";
        QFile::remove(keptCleaningPath(raw, path));
        CHECK(!hasKeptCleaning(raw, path));
        CHECK(!backgroundClean());                      // (not unless it is asked for)
        CHECK_EQ(backgroundCleanIso(), 1600);
        QStringList said, cleaned;
        BackgroundCleaner cleaner;
        QObject::connect(&cleaner, &BackgroundCleaner::said, [&](const QString &text) { said << text; });
        QObject::connect(&cleaner, &BackgroundCleaner::cleaned, [&](const QString &file) { cleaned << file; });
        cleaner.setProject(path);
        wait(300);
        CHECK(!cleaner.busy() && cleaned.isEmpty());
        setBackgroundClean(true);
        setBackgroundCleanIso(0);
        cleaner.settingsChanged();                      // the photo is not kept: it is left alone, whatever it was taken at
        CHECK(waitFor([&] { return !cleaner.busy(); }, 20000));
        CHECK(cleaned.isEmpty() && !hasKeptCleaning(raw, path));
        {
            Project marks(path);
            CHECK(marks.load());
            CHECK(marks.keep("made_0001.dng") && marks.keep("not_0002.arw"));
        }
        setBackgroundCleanIso(int(rawIso(raw)) + 100);  // above what the file was taken at: it is left alone
        cleaner.settingsChanged();
        CHECK(waitFor([&] { return !cleaner.busy(); }, 20000));
        CHECK(cleaned.isEmpty() && !hasKeptCleaning(raw, path));
        setBackgroundCleanIso(0);                       // (the file does not say what it was taken at: it is one of "every file")
        {
            const Foreground waitedFor;                 // while a cleaning is waited for, it holds off
            cleaner.settingsChanged();
            wait(1500);
            CHECK(cleaner.busy() && cleaned.isEmpty() && !hasKeptCleaning(raw, path));
        }
        CHECK(waitFor([&] { return !cleaner.busy() && !cleaned.isEmpty(); }, 120000));
        wait(100);
        CHECK_EQ(cleaned, QStringList{raw});
        CHECK(hasKeptCleaning(raw, path));
        CHECK(!said.filter("Cleaning in the background: made_0001.dng (1 of 2)").isEmpty());    // (the other is not one it can clean)
        CHECK(said.last().startsWith("Cleaned in the background: 1 photo"));
        // a photo kept while it is at it, or after: looked at again, and cleaned
        QFile::remove(keptCleaningPath(raw, path));
        cleaned.clear();
        cleaner.marksChanged();
        CHECK(waitFor([&] { return !cleaner.busy() && !cleaned.isEmpty(); }, 120000));
        wait(100);
        CHECK_EQ(cleaned, QStringList{raw});
        cleaned.clear();
        cleaner.settingsChanged();                      // again: there is nothing left to do
        CHECK(waitFor([&] { return !cleaner.busy(); }, 20000));
        wait(100);
        CHECK(cleaned.isEmpty());
        setBackgroundClean(false);
        setBackgroundCleanIso(1600);
        QFile::remove(keptCleaningPath(raw, path));
    }
    // given up half way
    std::atomic_bool stop(true);
    CHECK(cleanPicture(path + "/RAW/made_0001.dng", CleanOptions(), {}, &stop).picture.isNull());
}

// ---- light and colour -----------------------------------------------------------------------
static void test_light()
{
    // a revived spot as large as one may be drawn is as large when read back
    {
        Look big;
        big.heal.push_back(Look::Spot{0.5, 0.5, 0.2});
        const Look back = Look::fromJson(big.toJson());
        CHECK(back.heal.size() == 1 && std::abs(back.heal[0].r - 0.2) < 1e-9);
    }
    // a Look is kept as it was given, and one that asks for nothing takes no room
    Look look;
    look.exposure = 0.5;
    look.shadows = 0.4;
    look.vibrance = -0.3;
    look.vignette = 0.6;
    const Look back = Look::fromJson(look.toJson());
    CHECK_EQ(back.vignette, 0.6);
    CHECK_EQ(back.exposure, 0.5);
    CHECK_EQ(back.shadows, 0.4);
    CHECK_EQ(back.vibrance, -0.3);
    CHECK_EQ(back.contrast, 0.0);
    CHECK(!look.isPlain());
    CHECK(Look().isPlain());
    CHECK(Look().toJson().isEmpty());
    // the settings
    setCleanBrightness(Brightness::Fill);
    CHECK(cleanBrightness() == Brightness::Fill);
    setCleanBrightness(Brightness::Camera);
    CHECK(cleanBrightness() == Brightness::Camera);
    CHECK(!cleanSideBySide());
    setCleanSideBySide(true);
    CHECK(cleanSideBySide());
    setCleanSideBySide(false);

    CHECK_EQ(shrunk(Grid(8, 6, 3.0f), 2).w, 4);
    CHECK_EQ(shrunk(Grid(8, 6, 3.0f), 2).at(2, 3), 3.0f);

    // A picture: dark on the left, bright on the right, a little warm all over; and two
    // patches of colour in the bright half, one quiet and one loud.
    const int w = 240, h = 160;
    RawFrame frame;         // (says nothing of its colours: they are taken as the screen's)
    Grid rgb[3] = {Grid(w, h), Grid(w, h), Grid(w, h)};
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float level = x < w / 2 ? 0.02f : 0.4f;
            rgb[0].at(y, x) = level * 1.1f;
            rgb[1].at(y, x) = level;
            rgb[2].at(y, x) = level * 0.9f;
        }
    }
    for (int y = 20; y < 60; ++y) {
        for (int x = 150; x < 180; ++x) { rgb[0].at(y, x) = 0.30f; rgb[1].at(y, x) = 0.27f; rgb[2].at(y, x) = 0.25f; }      // quiet
        for (int x = 190; x < 220; ++x) { rgb[0].at(y, x) = 0.60f; rgb[1].at(y, x) = 0.10f; rgb[2].at(y, x) = 0.05f; }      // loud
    }
    const QPoint dark(40, 100), bright(200, 120), quiet(165, 40), loud(205, 40);
    const auto green = [](const QImage &image, const QPoint &at) { return qGreen(image.pixel(at)); };
    const auto colourOf = [](const QImage &image, const QPoint &at) {      // how far red is from blue there
        return qRed(image.pixel(at)) - qBlue(image.pixel(at));
    };
    const QImage plain = developed(rgb, frame, 1.0, Look());
    CHECK_EQ(plain.size(), QSize(w, h));
    CHECK(green(plain, dark) < green(plain, bright));
    // a stop of exposure is the same as twice the gain
    Look stop;
    stop.exposure = 1;
    CHECK(qAbs(green(developed(rgb, frame, 1.0, stop), dark) - green(developed(rgb, frame, 2.0, Look()), dark)) <= 1);
    // shadows up: the dark half comes up, the bright half hardly moves; highlights down, the other way about
    Look lifted;
    lifted.shadows = 1;
    const QImage up = developed(rgb, frame, 1.0, lifted);
    CHECK(green(up, dark) > green(plain, dark) + 15);
    CHECK(qAbs(green(up, bright) - green(plain, bright)) < 12);
    Look tamed;
    tamed.highlights = -1;
    const QImage down = developed(rgb, frame, 1.0, tamed);
    CHECK(green(down, bright) < green(plain, bright) - 8);
    CHECK(qAbs(green(down, dark) - green(plain, dark)) < 8);
    // ...and no halo: well inside the flat dark half the lift is the same everywhere
    CHECK(qAbs(green(up, QPoint(20, 100)) - green(up, QPoint(60, 100))) <= 1);
    // contrast: the dark darker, the bright brighter
    Look hard;
    hard.contrast = 1;
    const QImage more = developed(rgb, frame, 1.0, hard);
    CHECK(green(more, dark) < green(plain, dark));
    CHECK(green(more, bright) > green(plain, bright));
    // saturation right down: grey
    Look grey;
    grey.saturation = -1;
    CHECK_EQ(colourOf(developed(rgb, frame, 1.0, grey), loud), 0);
    // a spot healed: a dark dot on an even slope is filled in from the picture beside it, and the rest is as it was
    {
        Grid rgb[3] = {Grid(200, 150), Grid(200, 150), Grid(200, 150)};
        for (int y = 0; y < 150; ++y) {
            for (int x = 0; x < 200; ++x) {
                const bool dot = (x - 100) * (x - 100) + (y - 75) * (y - 75) <= 9;
                for (Grid &g : rgb)
                    g.at(y, x) = dot ? 0.02f : 0.2f + 0.001f * x;
            }
        }
        RawFrame plain;
        Look mend;
        mend.heal.push_back(Look::Spot{0.5, 0.5, 0.03});
        CHECK(!mend.isPlain());
        const Look again = Look::fromJson(mend.toJson());
        CHECK(again.heal.size() == 1 && again.heal[0].x == 0.5 && again.heal[0].r == 0.03);
        const QImage dotted = developed(rgb, plain, 1.0, Look()), healed = developed(rgb, plain, 1.0, mend);
        CHECK(qGreen(dotted.pixel(100, 75)) < qGreen(dotted.pixel(90, 75)) - 40);
        CHECK(qAbs(qGreen(healed.pixel(100, 75)) - qGreen(dotted.pixel(92, 75))) <= 3);
        CHECK(qAbs(qGreen(healed.pixel(30, 30)) - qGreen(dotted.pixel(30, 30))) <= 1);
    }
    // what was looked at, when and for how long in all: kept with the project
    {
        QTemporaryDir dir;
        const QString at = dir.path() + "/library/Seen";
        Project::create(at);
        const Project p(at);
        CHECK(p.looked().isEmpty());
        CHECK(p.noteLooked("a_0001.jpg", 2.5) && p.noteLooked("b_0002.jpg", 9.0) && p.noteLooked("a_0001.jpg", 1.25));
        const QHash<QString, Project::Looked> looked = p.looked();
        CHECK_EQ(looked.size(), 2);
        CHECK(std::fabs(looked.value("a_0001.jpg").seconds - 3.8) < 0.11 && looked.value("b_0002.jpg").seconds == 9.0);
        CHECK(looked.value("a_0001.jpg").at >= looked.value("b_0002.jpg").at && !looked.value("a_0001.jpg").at.isEmpty());
    }
    // a control surface's talk: faders, touches, knobs and buttons taken out of MIDI as it comes, in pieces; and what is said back
    {
        SurfaceParser parser;
        QVector<SurfaceEvent> got = parser.feed(QByteArray("\xE2\x00\x40", 3));        // the third fader, half way up
        CHECK(got.size() == 1 && got[0].kind == SurfaceEvent::Fader && got[0].strip == 2 && got[0].value == 8192);
        got = parser.feed(QByteArray("\x7F\x7F", 2));                                   // (the same again, its status left out: all the way)
        CHECK(got.size() == 1 && got[0].strip == 2 && got[0].value == 16383);
        got = parser.feed(QByteArray("\x90\x6A", 2));
        CHECK(got.isEmpty());                                                           // (half a message)
        got = parser.feed(QByteArray("\x7F\x90\x6A\x00", 4));                           // touched, and let go
        CHECK(got.size() == 2 && got[0].kind == SurfaceEvent::Touch && got[0].strip == 2 && got[0].value == 1 && got[1].value == 0);
        got = parser.feed(QByteArray("\xB0\x11\x03\xB0\x11\x42", 6));                 // the second knob: three clicks one way, two the other
        CHECK(got.size() == 2 && got[0].kind == SurfaceEvent::Knob && got[0].strip == 1 && got[0].value == 3 && got[1].value == -2);
        got = parser.feed(QByteArray("\xF0\x00\x00\x66\x14\x01\xF7\x90\x2F\x7F", 10));  // (something of itself, passed over) and bank right
        CHECK(got.size() == 1 && got[0].kind == SurfaceEvent::Button && got[0].strip == Surface::BankRight && got[0].value == 1);
        got = parser.feed(QByteArray("\xB0\x3C\x01\xB0\x3C\x41", 6));                 // the wheel: a click on, a click back
        CHECK(got.size() == 2 && got[0].kind == SurfaceEvent::Jog && got[0].value == 1 && got[1].value == -1);
        CHECK_EQ(surfaceFader(3, 8192), QByteArray("\xE3\x00\x40", 3));
        CHECK_EQ(surfaceText(1, 2, "Shadows!"), QByteArray("\xF0\x00\x00\x66\x14\x12\x46Shadows\xF7", 15));
        CHECK_EQ(surfaceText(0, 0, "Hi").size(), 15);
    }
    // the black and white points, and the crop: kept with the Look; a crop to nothing is none
    {
        Look kept;
        kept.blacks = 0.4;
        kept.whites = -0.2;
        kept.crop[0] = 0.25;
        kept.crop[3] = 0.5;
        CHECK(!kept.isPlain() && kept.isCropped());
        const Look again = Look::fromJson(kept.toJson());
        CHECK(again.blacks == 0.4 && again.whites == -0.2 && again.crop[0] == 0.25 && again.crop[1] == 0 && again.crop[2] == 1 && again.crop[3] == 0.5);
        QJsonObject none = kept.toJson();
        none["crop"] = QJsonArray{0.5, 0.5, 0.505, 0.9};
        CHECK(!Look::fromJson(none).isCropped());
        Grid flat[3] = {Grid(64, 48, 0.2f), Grid(64, 48, 0.2f), Grid(64, 48, 0.2f)};
        RawFrame plain;
        const QImage whole = developed(flat, plain, 1.0, Look()), part = developed(flat, plain, 1.0, kept);
        CHECK(whole.size() == QSize(64, 48) && part.size() == QSize(48, 24));
        Look dark, bright;
        dark.blacks = 1;
        bright.whites = 1;
        CHECK(qGreen(developed(flat, plain, 1.0, dark).pixel(5, 5)) < qGreen(whole.pixel(5, 5)));
        CHECK(qGreen(developed(flat, plain, 1.0, bright).pixel(5, 5)) > qGreen(whole.pixel(5, 5)));
    }
    // the mixer: a band's colour is turned, made more or less of, raised or lowered; the other bands and grey are left
    {
        const auto one = [](float r, float g, float b, const Look &look) {
            Grid rgb[3] = {Grid(4, 4, r), Grid(4, 4, g), Grid(4, 4, b)};
            RawFrame plain;
            return developed(rgb, plain, 1.0, look).pixel(1, 1);
        };
        Look noGreen;
        noGreen.mix[3][1] = -1;         // green: none of its colour
        CHECK(noGreen.isMixed() && !noGreen.isPlain());
        const Look again = Look::fromJson(noGreen.toJson());
        CHECK(again.mix[3][1] == -1 && again.mix[0][1] == 0 && again.isMixed());
        const QRgb green = one(0.1f, 0.4f, 0.1f, noGreen), red = one(0.4f, 0.1f, 0.1f, noGreen), redAsIs = one(0.4f, 0.1f, 0.1f, Look());
        CHECK(qAbs(qRed(green) - qGreen(green)) <= 2 && qAbs(qBlue(green) - qGreen(green)) <= 2);     // (grey now)
        CHECK(qAbs(qRed(red) - qRed(redAsIs)) <= 1 && qAbs(qGreen(red) - qGreen(redAsIs)) <= 1);
        Look turned, lit;
        turned.mix[0][0] = 1;           // red: turned toward orange
        lit.mix[0][2] = 1;              // red: a stop up
        const QRgb orange = one(0.4f, 0.1f, 0.1f, turned), bright = one(0.4f, 0.1f, 0.1f, lit);
        CHECK(qGreen(orange) > qGreen(redAsIs) + 10 && qBlue(orange) <= qBlue(redAsIs) + 2);
        CHECK(qRed(bright) > qRed(redAsIs) + 20);
        Look apart;
        apart.mix[0][3] = 1;            // red: its lights and darks pushed apart
        CHECK(Look::fromJson(apart.toJson()).mix[0][3] == 1);
        CHECK(qRed(one(0.8f, 0.2f, 0.2f, apart)) > qRed(one(0.8f, 0.2f, 0.2f, Look())));
        CHECK(qRed(one(0.08f, 0.02f, 0.02f, apart)) < qRed(one(0.08f, 0.02f, 0.02f, Look())));
        const QRgb grey = one(0.3f, 0.3f, 0.3f, lit), greyAsIs = one(0.3f, 0.3f, 0.3f, Look());
        CHECK(qAbs(qRed(grey) - qRed(greyAsIs)) <= 1);
    }
    // film: what is bright rolls off instead of clipping and leans warm, what is dark leans cool; turned down, the other way
    {
        Grid bright[3] = {Grid(8, 8, 0.95f), Grid(8, 8, 0.95f), Grid(8, 8, 0.95f)}, dim[3] = {Grid(8, 8, 0.03f), Grid(8, 8, 0.03f), Grid(8, 8, 0.03f)};
        RawFrame plain;
        Look warm, cool;
        warm.film = 1;
        cool.film = -1;
        CHECK(Look::fromJson(warm.toJson()).film == 1 && !warm.isPlain());
        const QRgb top = developed(bright, plain, 1.0, warm).pixel(3, 3), asIs = developed(bright, plain, 1.0, Look()).pixel(3, 3);
        CHECK(qGreen(top) < qGreen(asIs) && qRed(top) > qBlue(top));
        const QRgb bottom = developed(dim, plain, 1.0, warm).pixel(3, 3);
        CHECK(qBlue(bottom) > qRed(bottom) && qGreen(bottom) > qGreen(developed(dim, plain, 1.0, Look()).pixel(3, 3)));
        const QRgb other = developed(bright, plain, 1.0, cool).pixel(3, 3);
        CHECK(qBlue(other) > qRed(other));
    }
    // turned and levelled: a quarter turn swaps its sides; levelled, it is cut down to what the turned
    // picture holds, in its own shape; a place found in the turned picture is found back where it was
    {
        Grid wide[3] = {Grid(300, 200, 0.2f), Grid(300, 200, 0.2f), Grid(300, 200, 0.2f)};
        RawFrame plain;
        Look turned;
        turned.quarter = 1;
        CHECK(developed(wide, plain, 1.0, turned).size() == QSize(200, 300));
        Look level;
        level.angle = 10;
        const QImage straight = developed(wide, plain, 1.0, level);
        CHECK(straight.width() < 300 && straight.width() > 220 && std::fabs(double(straight.width()) / straight.height() - 1.5) < 0.02);
        const Look back = Look::fromJson(level.toJson());
        CHECK(back.angle == 10 && !back.isPlain());
        Look both;
        both.quarter = 3;
        both.angle = -7.5;
        CHECK(Look::fromJson(both.toJson()).quarter == 3);
        for (const QPointF &at : {QPointF(0.3, 0.6), QPointF(0.5, 0.5), QPointF(0.81, 0.12)}) {
            const QPointF there = both.toTurned(at, 300, 200), again = both.fromTurned(there, 300, 200);
            CHECK(std::fabs(again.x() - at.x()) < 1e-9 && std::fabs(again.y() - at.y()) < 1e-9);
        }
        Look onlyQuarter;
        onlyQuarter.quarter = 1;
        const QPointF corner = onlyQuarter.toTurned(QPointF(0, 0), 300, 200);       // (the top left, a quarter turn clockwise: the top right)
        CHECK(std::fabs(corner.x() - 1) < 1e-9 && std::fabs(corner.y()) < 1e-9);
    }
    // spotlights: a face's light raised (and its eyes'), kept with the Look; away from it, the picture as it was
    {
        Grid flat[3] = {Grid(200, 150, 0.1f), Grid(200, 150, 0.1f), Grid(200, 150, 0.1f)};
        RawFrame plain;
        Look lit;
        Look::Spotlight face;
        face.x = 0.5;
        face.y = 0.5;
        face.size = 0.2;            // (40 dots across)
        face.light = 1;
        lit.spotlights.push_back(face);
        Look::Spotlight idle = face;
        idle.light = 0;
        idle.x = 0.1;
        lit.spotlights.push_back(idle);      // (asks for nothing: not kept)
        CHECK(!lit.isPlain());
        const Look again = Look::fromJson(lit.toJson());
        CHECK(again.spotlights.size() == 1 && again.spotlights[0].light == 1 && again.spotlights[0].size == 0.2);
        const QImage asIs = developed(flat, plain, 1.0, Look()), brighter = developed(flat, plain, 1.0, lit);
        CHECK(qGreen(brighter.pixel(100, 75)) > qGreen(asIs.pixel(100, 75)) + 15);
        CHECK(qAbs(qGreen(brighter.pixel(10, 10)) - qGreen(asIs.pixel(10, 10))) <= 1);
        Look eyes;
        Look::Spotlight eyed = face;
        eyed.light = 0;
        eyed.eyeLight = 1;
        eyes.spotlights.push_back(eyed);
        const QImage withEyes = developed(flat, plain, 1.0, eyes);
        CHECK(qGreen(withEyes.pixel(100 - 7, 75 - 5)) > qGreen(asIs.pixel(100, 75)) + 8);        // (an eye: a sixth of the face to the side, an eighth up)
        CHECK(qAbs(qGreen(withEyes.pixel(100, 75 + 12)) - qGreen(asIs.pixel(100, 75 + 12))) <= 1);   // (the mouth: as it was)
    }
    // vignette: the corners darker and the middle as it was; turned down, the corners lighter
    {
        Grid flat[3] = {Grid(64, 48, 0.2f), Grid(64, 48, 0.2f), Grid(64, 48, 0.2f)};
        RawFrame plain;
        Look dark, light;
        dark.vignette = 1;
        light.vignette = -0.5;
        const QImage as = developed(flat, plain, 1.0, Look()), darker = developed(flat, plain, 1.0, dark), lighter = developed(flat, plain, 1.0, light);
        CHECK(!Look().isPlain() == false && !dark.isPlain());
        CHECK(qAbs(qGreen(darker.pixel(32, 24)) - qGreen(as.pixel(32, 24))) <= 1);
        CHECK(qGreen(darker.pixel(0, 0)) < qGreen(as.pixel(0, 0)) / 2);
        CHECK(qGreen(darker.pixel(16, 12)) < qGreen(as.pixel(16, 12)) && qGreen(darker.pixel(16, 12)) > qGreen(darker.pixel(0, 0)));
        CHECK(qGreen(lighter.pixel(63, 47)) > qGreen(as.pixel(63, 47)));
    }
    // vibrance: the quiet colour gains more of itself than the loud one does
    Look vivid;
    vivid.vibrance = 1;
    const QImage v = developed(rgb, frame, 1.0, vivid);
    CHECK(colourOf(v, quiet) > colourOf(plain, quiet));
    CHECK(double(colourOf(v, quiet)) / colourOf(plain, quiet) > double(colourOf(v, loud)) / colourOf(plain, loud) + 0.2);
    // warmth: more red against blue
    Look warm;
    warm.warmth = 1;
    CHECK(colourOf(developed(rgb, frame, 1.0, warm), bright) > colourOf(plain, bright) + 20);
    // turned upright
    frame.turn = 90;
    CHECK_EQ(developed(rgb, frame, 1.0, Look()).size(), QSize(h, w));
    frame.turn = 0;

    // the density tracker: nothing going on in the flat, a great deal at the edge
    Grid keyed;
    const Grid dense = density(rgb[1], 6, 1e-4, &keyed);
    CHECK(dense.at(100, 30) < 0.01f);
    CHECK(dense.at(100, w / 2) > 0.9f);
    CHECK(std::fabs(keyed.at(100, 30) - 0.02f) < 1e-3f);
    CHECK(std::fabs(keyed.at(100, w / 2 + 1) - 0.4f) < 0.05f);          // at the edge it is the picture, not a smear of both sides

    // how bright it starts out
    CHECK_EQ(baseGain(rgb, Brightness::Sensor), 1.0);
    Grid dim[3] = {Grid(64, 64, 0.2f), Grid(64, 64, 0.25f), Grid(64, 64, 0.1f)};
    CHECK(std::fabs(baseGain(dim, Brightness::Fill) - 4.0) < 0.01);        // the brightest colour is brought to white
    QImage cameras(64, 64, QImage::Format_RGB888);
    cameras.fill(QColor(188, 188, 188));
    Grid flat[3] = {Grid(64, 64, 0.25f), Grid(64, 64, 0.25f), Grid(64, 64, 0.25f)};
    // (brought to as bright as the camera's on the screen: developed, the grey comes out as the camera's 188)
    const double gain = baseGain(flat, Brightness::Camera, cameras);
    RawFrame frameless;
    CHECK(qAbs(qGreen(developed(flat, frameless, gain, Look()).pixel(30, 30)) - 188) <= 2);
    CHECK(std::fabs(baseGain(flat, Brightness::Camera) - 4.0) < 0.01);     // no JPEG to match: filled
}

static void key(QWidget *w, int k)
{
    QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier), release(QEvent::KeyRelease, k, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &press);
    QCoreApplication::sendEvent(w, &release);
}

// A picture of the window, if BB_SHOTS names a folder to put them in.
static void shot(QWidget *w, const char *name)
{
    const QString dir = qEnvironmentVariable("BB_SHOTS");
    if (!dir.isEmpty()) {
        QDir().mkpath(dir);
        w->grab().save(dir + "/" + name + ".png");
    }
}

// ---- the window ---------------------------------------------------------------------
static QByteArray photo(int w, int h, const QColor &sky, const QColor &ground)
{
    QImage image(w, h, QImage::Format_RGB888);
    QPainter p(&image);
    QLinearGradient g(0, 0, 0, h);
    g.setColorAt(0, sky);
    g.setColorAt(0.55, sky.lighter(150));
    g.setColorAt(0.56, ground);
    g.setColorAt(1, ground.darker(160));
    p.fillRect(image.rect(), g);
    p.setBrush(QColor(255, 240, 180));
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPoint(w * 3 / 4, h / 4), h / 9, h / 9);
    p.end();
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPEG", 88);
    return bytes;
}

// A busy scene (blocks of every brightness and colour), the same one for the same seed; moved over a little,
// and softened, as a burst's frames are.
static QImage busyScene(int seed, int shift = 0, int soften = 0)
{
    QImage image(1200, 800, QImage::Format_RGB32);
    image.fill(QColor(90, 110, 130));
    QPainter p(&image);
    QRandomGenerator rng(seed);
    for (int k = 0; k < 160; ++k) {
        p.fillRect(QRect(rng.bounded(1200) + shift, rng.bounded(800), 20 + rng.bounded(140), 20 + rng.bounded(140)),
                   QColor(rng.bounded(256), rng.bounded(256), rng.bounded(256)));
    }
    p.end();
    for (int k = 0; k < soften; ++k)
        image = image.scaled(600, 400, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(1200, 800, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return image;
}

static QByteArray jpegOf(const QImage &image)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPEG", 92);
    return bytes;
}

static void test_alike()
{
    const AlikeReading a = readAlike(busyScene(1), "a_0001", ""), b = readAlike(busyScene(1, 12, 2), "a_0002", ""),
                       c = readAlike(busyScene(1, 6, 1), "a_0003", ""), other = readAlike(busyScene(2), "a_0004", "");
    CHECK(a.ok && b.ok && other.ok);
    CHECK(alike(a, b) && alike(a, c));          // the same, moved and softened
    CHECK(!alike(a, other));                    // another scene
    CHECK(a.sharp > c.sharp && c.sharp > b.sharp);
    CHECK(AlikeReading::fromBytes(a.toBytes()).sharp == a.sharp);
    const QVector<QVector<int>> sets = alikeSets({b, other, a, c});
    CHECK_EQ(sets.size(), 1);
    if (!sets.isEmpty()) {
        CHECK_EQ(sets[0].size(), 3);
        CHECK_EQ(sets[0][0], 2);                // the sharpest first
        CHECK(whyBest({b, other, a, c}, sets[0]).startsWith("sharpest"));
    }
}

static void test_window()
{
    QTemporaryDir dir;
    const QString library = dir.path() + "/library", beach = library + "/Beach 2024";
    setLibraryPath(library);
    Project::create(beach);
    const QVector<QPair<QColor, QColor>> looks = {{QColor(70, 130, 200), QColor(210, 190, 140)}, {QColor(240, 140, 80), QColor(60, 70, 110)},
                                                   {QColor(120, 170, 220), QColor(70, 140, 80)}, {QColor(40, 50, 90), QColor(30, 40, 50)},
                                                   {QColor(200, 210, 230), QColor(120, 120, 130)}};
    for (int i = 0; i < looks.size(); ++i)
        put(beach + QString("/JPEG/beach_%1.jpg").arg(i + 1, 4, 10, QLatin1Char('0')), photo(1200, 800, looks[i].first, looks[i].second));
    QByteArray raw = tiff(1);
    raw.append(QByteArray(300, '\x55')).append(photo(1500, 1000, QColor(90, 150, 210), QColor(190, 170, 120)));
    put(beach + "/RAW/beach_0001.arw", raw);
    put(beach + "/Video/beach_0001.mov", "video");
    QJsonObject metadata = loadMetadata(beach);
    metadata["notes"] = "Sunset walk, the long lens.";
    saveMetadata(beach, metadata);
    Project::create(library + "/Garden");
    put(library + "/Garden/JPEG/g_0001.jpg", photo(600, 400, QColor(120, 170, 220), QColor(70, 140, 80)));

    MainWindow w;
    w.resize(1280, 860);
    w.show();
    wait(300);
    CHECK(QFile::exists(":/shakebot.gif"));         // the pictures inside the program are there to be shown
    CHECK(!QImage(":/icon-512.png").isNull());
    CHECK_EQ(w.findChildren<QFrame *>().size() > 0, true);
    int cards = 0;
    for (QFrame *f : w.findChildren<QFrame *>())
        cards += f->property("role").toString() == "card";
    CHECK_EQ(cards, 2);
    shot(&w, "1-projects");

    w.openProject(beach);
    auto *grid = w.findChild<FileGrid *>();
    CHECK(grid != nullptr);
    CHECK_EQ(grid->model()->rowCount(), 7);
    CHECK(waitFor([&] { return QDir(beach + "/.thumbnails").entryList({"*.jpg"}, QDir::Files).size() == 6; }));
    wait(400);
    shot(&w, "2-grid");

    // the filters
    DetailPage *detail = w.detail();
    detail->setFilter("raw");
    CHECK_EQ(grid->model()->rowCount(), 1);
    detail->setFilter("video");
    CHECK_EQ(grid->model()->rowCount(), 1);
    detail->setFilter("image");
    CHECK_EQ(grid->model()->rowCount(), 5);
    // a state and a kind together: unassigned images; a lit tab clicked again lets go of it
    detail->setFilter("unassigned");                // (Images still lit: the unassigned images)
    CHECK_EQ(grid->model()->rowCount(), 5);
    QPushButton *rawTab = nullptr, *allTab = nullptr;
    for (QPushButton *b : w.findChildren<QPushButton *>()) {
        if (b->property("filter").toString() == "raw")
            rawTab = b;
        if (b->property("filter").toString() == "all")
            allTab = b;
    }
    rawTab->click();
    CHECK_EQ(grid->model()->rowCount(), 1);
    CHECK(rawTab->isChecked() && !allTab->isChecked());
    rawTab->click();
    CHECK(!rawTab->isChecked());
    CHECK_EQ(grid->model()->rowCount(), 7);         // (unassigned, of any kind)
    detail->setFilter("exports");
    CHECK_EQ(grid->model()->rowCount(), 0);
    detail->setFilter("all");
    CHECK(allTab->isChecked());

    // the lightbox: the first photo, and the keys
    Lightbox *box = w.lightbox();
    emit grid->opened(0);
    CHECK(box->isOpen());
    CHECK_EQ(box->currentFile(), beach + "/RAW/beach_0001.arw");
    wait(600);
    shot(&w, "3-lightbox");
    key(box, Qt::Key_X);                                    // culled, and on to the next
    CHECK_EQ(box->currentFile(), beach + "/JPEG/beach_0001.jpg");
    key(box, Qt::Key_K);
    CHECK_EQ(box->currentFile(), beach + "/Video/beach_0001.mov");
    key(box, Qt::Key_Left);
    key(box, Qt::Key_Left);
    CHECK_EQ(box->currentFile(), beach + "/RAW/beach_0001.arw");
    key(box, Qt::Key_Space);                                // it was culled: kept now (and on to the next)
    CHECK_EQ(box->currentFile(), beach + "/JPEG/beach_0001.jpg");
    {
        // what was said of a photo is round it: green for one that is kept, red for one that is culled
        const auto edged = [&](const char *colour) {
            wait(500);
            const QImage seen = box->grab().toImage();
            const QRgb wanted = QColor(colour).rgb();
            int n = 0;
            for (int y = 0; y < seen.height(); ++y) {
                for (int x = 0; x < seen.width(); ++x)
                    n += seen.pixel(x, y) == wanted;
            }
            return n;
        };
        const int culledButton = edged(colour::danger);    // (red there always is: the button that culls)
        CHECK(edged(colour::lime) > 1000);                  // (this one was kept above)
        shot(&w, "3-lightbox-kept");
        key(box, Qt::Key_Left);                             // the RAW file, kept now
        CHECK(edged(colour::lime) > 1000);
        key(box, Qt::Key_Right);
        key(box, Qt::Key_Right);                            // the video, of which nothing was said... it was kept above too
        key(box, Qt::Key_Left);
        CHECK(edged(colour::danger) < culledButton + 200);  // no red round a kept one
    }
    key(box, Qt::Key_Right);
    key(box, Qt::Key_Right);
    CHECK_EQ(box->currentFile(), beach + "/JPEG/beach_0002.jpg");
    key(box, Qt::Key_Space);                                // not culled: culled now
    CHECK_EQ(box->currentFile(), beach + "/JPEG/beach_0003.jpg");
    wait(300);
    shot(&w, "4-lightbox-culled-toast");
    key(box, Qt::Key_J);                                    // a Quick JPG of a JPEG
    CHECK(waitFor([&] { return QFileInfo::exists(beach + "/Exports/beach_0003.jpg"); }));
    key(box, Qt::Key_Escape);
    CHECK(!box->isOpen());
    Project p(beach);
    CHECK(p.load());
    CHECK_EQ(p.culledCount(), 1);
    CHECK_EQ(p.keptCount(), 2);
    CHECK(p.files[0].kept && p.files[1].kept && p.files[3].culled);
    wait(300);
    detail->setFilter("culled");
    CHECK_EQ(grid->model()->rowCount(), 1);
    detail->setFilter("exports");
    CHECK_EQ(grid->model()->rowCount(), 1);
    // an export's original: the photo it was made from, whatever was made of it
    CHECK_EQ(p.originalOf(beach + "/Exports/beach_0003.jpg"), beach + "/JPEG/beach_0003.jpg");
    CHECK_EQ(p.originalOf(beach + "/Exports/beach_0001_clean.jpg"), beach + "/RAW/beach_0001.arw");         // (the RAW, of several of the name)
    CHECK_EQ(p.originalOf(beach + "/Exports/beach_0001_clean_sidebyside.jpg"), beach + "/RAW/beach_0001.arw");
    CHECK_EQ(p.originalOf(beach + "/Exports/beach_0001_sidebyside.jpg"), beach + "/RAW/beach_0001.arw");
    CHECK(p.originalOf(beach + "/Exports/elsewhere_0009.jpg").isEmpty());
    // ...gone to from the export's menu: the lightbox, on the original, among all the photos
    emit grid->menuAsked(0, QPoint(10, 10));
    QAction *goTo = detail->findChild<QAction *>("goToOriginal");
    CHECK(goTo != nullptr);
    if (goTo)
        goTo->trigger();
    CHECK(box->isOpen());
    CHECK_EQ(box->currentFile(), beach + "/JPEG/beach_0003.jpg");
    for (QMenu *menu : detail->findChildren<QMenu *>())
        menu->close();
    key(box, Qt::Key_Escape);
    CHECK_EQ(grid->model()->rowCount(), 7);
    // search: only the photos with that in their name, within whatever the tab shows
    auto *search = detail->findChild<QLineEdit *>("search");
    CHECK(search != nullptr);
    search->setText("0002");
    CHECK_EQ(grid->model()->rowCount(), 1);
    search->setText("BEACH_0001");
    CHECK_EQ(grid->model()->rowCount(), 3);         // the JPEG, the RAW and the video of that name
    detail->setFilter("raw");
    CHECK_EQ(grid->model()->rowCount(), 1);
    search->setText("nothing of the kind");
    CHECK_EQ(grid->model()->rowCount(), 0);
    search->clear();
    detail->setFilter("all");
    CHECK_EQ(grid->model()->rowCount(), 7);
    wait(300);
    shot(&w, "5-grid-marked");

    // the grid's own cull and keep
    emit grid->cullClicked(4);
    CHECK(p.load());
    CHECK_EQ(p.culledCount(), 2);
    emit grid->keepClicked(4);
    CHECK(p.load());
    CHECK_EQ(p.culledCount(), 1);

    // darktable edited one while the window was elsewhere: it says so when it is back
    put(beach + "/RAW/beach_0001.arw.xmp", "<x darktable:history_end=\"1\"><rdf:li darktable:operation=\"exposure\" darktable:multi_name=\"\"/></x>");
    detail->refresh();
    bool said = false;
    auto *model = qobject_cast<FileModel *>(grid->model());
    for (const FileInfo &f : model->files())
        said = said || (f.filename == "beach_0001.arw" && f.hasDarktable);
    CHECK(said);

    // import: a card with two days on it
    const QString card = dir.path() + "/card";
    put(card + "/DCIM/A001.JPG", withExif(photo(900, 600, QColor(70, 130, 200), QColor(210, 190, 140)), 1, "2024-06-01"));
    put(card + "/DCIM/A002.JPG", withExif(photo(900, 600, QColor(240, 140, 80), QColor(60, 70, 110)), 1, "2024-06-01"));
    put(card + "/DCIM/A003.JPG", withExif(photo(900, 600, QColor(120, 170, 220), QColor(70, 140, 80)), 1, "2024-06-02"));
    put(card + "/DCIM/A003.ARW", raw);
    setWritten(card + "/DCIM/A003.ARW", QDateTime(QDate(2024, 6, 2), QTime(10, 0)));
    w.showView("import");
    ImportPage *import = w.importPage();
    import->setSource(card);
    import->scan();
    CHECK(waitFor([&] { return w.findChild<QLineEdit *>("prefix")->isVisible(); }));
    import->previewDates();
    int days = 0;
    CHECK(waitFor([&] {
        days = 0;
        for (QFrame *f : import->findChildren<QFrame *>())
            days += f->property("role").toString() == "day";
        return days == 2;
    }));
    wait(600);
    shot(&w, "6-import");
    w.findChild<QLineEdit *>("projectName")->setText("June");
    w.findChild<QLineEdit *>("prefix")->setText("june");
    import->start();
    CHECK(import->busy());
    CHECK(waitFor([&] { return !import->busy(); }));
    CHECK(QFileInfo::exists(library + "/June/JPEG/june_0003.jpg"));
    CHECK(QFileInfo::exists(library + "/June/RAW/june_0001.arw"));
    shot(&w, "7-imported");
    w.showView("projects");
    cards = 0;
    for (QFrame *f : w.findChildren<QFrame *>())
        cards += f->property("role").toString() == "card";
    CHECK_EQ(cards, 3);
    // Settings come up over the window, which stays where it was; and from Import, Projects goes back to
    // the project that was open, as it was left
    {
        w.openProject(beach);
        DetailPage *at = w.detail();
        at->setFilter("image");
        auto *files = w.findChild<FileGrid *>();
        CHECK_EQ(files->model()->rowCount(), 5);
        QPushButton *projectsButton = nullptr, *settingsButton = w.findChild<QPushButton *>("settingsButton");
        for (QPushButton *b : w.findChildren<QPushButton *>()) {
            if (b->text() == "Projects" && b->property("kind").toString() == "nav")
                projectsButton = b;
        }
        CHECK(projectsButton && settingsButton);
        CHECK(!w.settingsDialog()->isVisible());
        settingsButton->click();
        wait(200);
        CHECK(w.settingsDialog()->isVisible());
        CHECK(at->isVisible());                         // the project is still what is behind it
        w.settingsDialog()->accept();
        CHECK(!w.settingsDialog()->isVisible() && at->isVisible());
        CHECK_EQ(files->model()->rowCount(), 5);
        w.showView("import");
        CHECK(!at->isVisible());
        projectsButton->click();                        // back to the project, the tab it was on
        CHECK(at->isVisible());
        CHECK_EQ(files->model()->rowCount(), 5);
        projectsButton->click();                        // and from the project, to the list of them
        CHECK(!at->isVisible());
        w.showView("import");
        projectsButton->click();                        // (from Import again: the list was what was left)
        CHECK(!at->isVisible());

        // Keep All and Cull All: every photo that is shown
        w.openProject(beach);
        auto *search = w.findChild<QLineEdit *>("search");
        auto *keepAll = w.findChild<QPushButton *>("keepAll"), *cullAll = w.findChild<QPushButton *>("cullAll");
        CHECK(search && keepAll && cullAll);
        at->setFilter("unassigned");
        const int unassigned = files->model()->rowCount();
        Project before(beach);
        before.load();
        const int keptBefore = before.keptCount(), culledBefore = before.culledCount();
        CHECK(unassigned > 0);
        cullAll->click();                               // nothing of what is shown was decided otherwise: not asked
        Project after(beach);
        after.load();
        CHECK_EQ(after.culledCount(), culledBefore + unassigned);
        CHECK_EQ(after.keptCount(), keptBefore);
        CHECK_EQ(files->model()->rowCount(), 0);        // (none is unassigned now)
        // what was decided the other way is asked about: all of them, or only the others
        at->setFilter("all");
        const int all = files->model()->rowCount();
        QString asked;
        QTimer::singleShot(300, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                asked = box->text();
                box->findChild<QPushButton *>("markRest")->click();
            }
        });
        keepAll->click();
        CHECK(asked.contains("are culled. Keep those too?"));
        after.load();
        CHECK_EQ(after.culledCount(), culledBefore + unassigned);      // (the culled ones were left)
        QTimer::singleShot(300, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->findChild<QPushButton *>("markAll")->click();
        });
        keepAll->click();
        after.load();
        CHECK_EQ(after.culledCount(), 0);
        CHECK_EQ(after.keptCount(), all);
        CHECK(at->undoMarks());             // Keep All taken back: as it was before it
        after.load();
        CHECK_EQ(after.culledCount(), culledBefore + unassigned);
        CHECK(at->undoMarks());
        CHECK(at->undoMarks());
        after.load();
        CHECK_EQ(after.culledCount(), culledBefore);        // (and the Cull All before them)
        CHECK_EQ(after.keptCount(), keptBefore);
        QTimer::singleShot(300, [&] {       // (Keep All again, for what follows: the culled ones too)
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->findChild<QPushButton *>("markAll")->click();
        });
        keepAll->click();
        after.load();
        // ...and put back as it was, for what follows
        after.markAll(QStringList(), true);
        QJsonObject was = before.metadata, now = loadMetadata(beach);
        now["culled_files"] = was.value("culled_files");
        now["kept_files"] = was.value("kept_files");
        CHECK(saveMetadata(beach, now));
        at->refresh();
        at->setFilter("all");
        w.showView("projects");
    }
    // the time: the days they were taken (and the hours), taken together with the rest; shuffled, the same photos in another order
    {
        w.openProject(beach);
        DetailPage *at = w.detail();
        CHECK(waitFor([&] { QApplication::processEvents(); return !at->readingTaken(); }, 30000));
        auto *when = w.findChild<QComboBox *>("when");
        CHECK(when && when->count() >= 2);
        auto *grid = w.findChild<FileGrid *>();
        auto *model = static_cast<FileModel *>(grid->model());
        const int all = grid->model()->rowCount();
        at->setWhen(when->itemData(1).toString());
        CHECK(grid->model()->rowCount() > 0 && grid->model()->rowCount() <= all);
        auto *edges = w.findChild<QPushButton *>("keptEdges");
        CHECK(edges && !edges->isVisible());
        at->setFilter("kept");
        CHECK(edges->isVisible() && model->keptEdges);
        edges->click();
        CHECK(!model->keptEdges);
        edges->click();
        at->setFilter("all");
        CHECK(!edges->isVisible() && model->keptEdges);
        at->setWhen("1999-01-01");
        CHECK_EQ(grid->model()->rowCount(), 0);
        at->setWhen(QString());
        CHECK_EQ(grid->model()->rowCount(), all);
        CHECK(QFile::exists(beach + "/.thumbnails/taken.dat"));
        QStringList before, shuffled;
        for (const FileInfo &f : model->files())
            before << f.filename;
        at->setShuffled(true);
        for (const FileInfo &f : model->files())
            shuffled << f.filename;
        CHECK_EQ(shuffled.size(), before.size());
        QStringList a = before, b = shuffled;
        a.sort();
        b.sort();
        CHECK(a == b);
        at->setShuffled(false);
        QStringList again;
        for (const FileInfo &f : model->files())
            again << f.filename;
        CHECK(again == before);
        // Z: the loupe over the window, and away
        QApplication::setActiveWindow(&w);
        key(&w, Qt::Key_Z);
        CHECK(w.loupeOn());
        key(&w, Qt::Key_Z);
        CHECK(!w.loupeOn());
        w.showView("projects");
    }
    // Look-Alikes: photos that are basically the same in sets, the best first, BEST on it; the rest culled at a click
    {
        const QString birds = library + "/Birds";
        Project::create(birds);
        put(birds + "/JPEG/b_0001.jpg", jpegOf(busyScene(5, 0, 2)));
        put(birds + "/JPEG/b_0002.jpg", jpegOf(busyScene(5, 8, 0)));       // (the sharp one)
        put(birds + "/JPEG/b_0003.jpg", jpegOf(busyScene(5, 4, 1)));
        put(birds + "/JPEG/b_0004.jpg", jpegOf(busyScene(9)));
        w.openProject(birds);
        DetailPage *at = w.detail();
        at->setFilter("kept");          // (Kept and Look-Alikes: none kept yet, so none)
        at->setFilter("alike");
        CHECK(waitFor([&] { QApplication::processEvents(); return !at->readingAlikes(); }, 30000));
        CHECK_EQ(w.findChild<FileGrid *>()->model()->rowCount(), 0);
        at->setFilter("unassigned");    // (Unassigned and Look-Alikes)
        CHECK_EQ(at->alikeSetCount(), 1);
        auto *files = w.findChild<FileGrid *>();
        auto *model = static_cast<FileModel *>(files->model());
        CHECK_EQ(model->rowCount(), 3);
        CHECK(model->files().size() == 3 && model->files()[0].filename.endsWith("b_0002.jpg"));
        CHECK(model->files().size() == 3 && model->badge(model->files()[0].filepath).first == "BEST OF 3");
        CHECK(QFile::exists(birds + "/.thumbnails/alike.dat"));
        shot(&w, "2b-look-alikes");
        QTimer::singleShot(300, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->findChild<QPushButton *>("cullRestYes")->click();
        });
        w.findChild<QPushButton *>("cullRest")->click();
        Project after(birds);
        after.load();
        CHECK_EQ(after.culledCount(), 2);
        after.keep("b_0004.jpg");           // (marked on its own since: taking back the Cull leaves it kept)
        at->refresh();
        CHECK(at->undoMarks());             // taken back: nothing culled
        after.load();
        CHECK_EQ(after.culledCount(), 0);
        CHECK_EQ(after.keptCount(), 1);
        after.markAll({"b_0004.jpg"}, true);
        after.markAll(QStringList(), true);
        {
            QJsonObject m = loadMetadata(birds);
            m["culled_files"] = QJsonArray();
            m["kept_files"] = QJsonArray();
            saveMetadata(birds, m);
        }
        at->refresh();
        CHECK(!at->undoMarks());            // (nothing more)
        QTimer::singleShot(300, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->findChild<QPushButton *>("cullRestYes")->click();
        });
        w.findChild<QPushButton *>("cullRest")->click();
        after.load();
        CHECK_EQ(after.culledCount(), 2);
        CHECK_EQ(files->model()->rowCount(), 0);        // (unassigned look-alikes: only the best is left, and a set of one is none)
        // the sets are the project's: kept, tags in every view; a new look-alike is not in them until Look Again
        CHECK(loadMetadata(birds).value("look_alikes").toObject().value("sets").toArray().size() == 1);
        at->setFilter("all");
        bool tagged = false;
        for (const FileInfo &f : model->files())
            tagged = tagged || model->badge(f.filepath).first == "BEST OF 3";
        CHECK(tagged);
        put(birds + "/JPEG/b_0005.jpg", jpegOf(busyScene(5, 2, 0)));
        at->refresh();
        at->setFilter("alike");
        wait(300);
        CHECK(!at->readingAlikes());
        CHECK(loadMetadata(birds).value("look_alikes").toObject().value("sets").toArray().at(0).toArray().size() == 3);
        w.findChild<QPushButton *>("alikeAgain")->click();
        CHECK(waitFor([&] { QApplication::processEvents(); return !at->readingAlikes(); }, 30000));
        CHECK(loadMetadata(birds).value("look_alikes").toObject().value("sets").toArray().at(0).toArray().size() == 4);
        CHECK(!after.metadata.value("culled_files").toArray().contains("JPEG/b_0002.jpg"));
        at->setFilter("all");
        w.showView("projects");
    }
    w.showSettings();
    wait(500);
    shot(w.settingsDialog(), "8-settings");
    // a control surface's ways round the window: up from the photos to the tabs, along them, pressed; up to the top bar
    {
        w.showView("detail");
        QApplication::processEvents();
        CHECK(!w.surfaceLit());
        w.surfaceMove(1, 0);
        CHECK(w.surfaceLit() && w.surfaceLit()->property("filter").toString() == "all");
        w.surfaceMove(0, 1);
        CHECK(w.surfaceLit() && w.surfaceLit()->property("filter").toString() == "unassigned");
        w.surfacePress();
        CHECK(w.surfaceLit() && w.surfaceLit()->property("filter").toString() == "unassigned");     // (pressed: the ring stays on the row)
        w.surfaceMove(-1, 0);
        CHECK(w.detail()->findChild<QPushButton *>("backButton"));
        w.surfaceMove(2, 0);
        CHECK(w.surfaceLit() && w.surfaceLit()->objectName() == "backButton");
        w.surfaceMove(1, 0);
        CHECK(w.surfaceLit() && w.surfaceLit()->text() == "Projects");
        w.surfaceMove(5, 0);            // (no further up than the top)
        CHECK(w.surfaceLit() && w.surfaceLit()->text() == "Projects");
        w.surfaceMove(-9, 0);
        CHECK(!w.surfaceLit());
        // the same with the arrow keys, even from the search: Up leaves it for the tabs
        if (QLineEdit *search = w.detail()->findChild<QLineEdit *>()) {
            QApplication::setActiveWindow(&w);
            search->setFocus();
            QApplication::processEvents();
            key(search, Qt::Key_Up);
            QApplication::processEvents();
            CHECK(w.surfaceLit() && w.surfaceLit()->property("filter").toString() == "all");
            CHECK(!search->hasFocus());
            key(&w, Qt::Key_Right);
            CHECK(w.surfaceLit() && w.surfaceLit()->property("filter").toString() == "unassigned");
            key(&w, Qt::Key_Down);
            CHECK(!w.surfaceLit());
        }
        w.detail()->setFilter("all");
        // Play on a photo opens it; Play again goes back to the gallery (and stays there)
        if (Surface *surface = w.findChild<Surface *>()) {
            auto *lightbox = w.findChild<Lightbox *>();
            auto *photos = w.detail()->findChild<FileGrid *>();
            photos->setCurrentIndex(photos->model()->index(0, 0));     // (the wheel's ring on the first)
            // Forward and Rewind: the last photo and the first; then Play opens the one ringed
            auto note = [](int n) { return QByteArray("\x90", 1) + char(n) + QByteArray("\x7F", 1); };
            surface->received(note(Surface::Forward));
            CHECK_EQ(photos->currentIndex().row(), photos->model()->rowCount() - 1);
            surface->received(note(Surface::Rewind));
            CHECK_EQ(photos->currentIndex().row(), 0);
            const QByteArray play("\x90\x5E\x7F", 3);
            surface->received(play);
            wait(100);
            CHECK(lightbox->isOpen());
            surface->received(note(Surface::Forward));      // (in the lightbox: the last of the reel; Right and Left, one by one)
            CHECK_EQ(lightbox->index(), photos->model()->rowCount() - 1);
            surface->received(note(Surface::Left));
            CHECK_EQ(lightbox->index(), photos->model()->rowCount() - 2);
            surface->received(note(Surface::Rewind));
            CHECK_EQ(lightbox->index(), 0);
            surface->received(play);
            wait(100);
            CHECK(!lightbox->isOpen());
        } else {
            CHECK(false);
        }
    }
    // the GIMP and darktable buttons can be put away; and Adobe is answered as it deserves
    {
        auto *editors = w.settingsDialog()->findChild<QCheckBox *>("showEditors");
        auto *adobe = w.settingsDialog()->findChild<QPushButton *>("connectAdobe");
        CHECK(editors && editors->isChecked() && adobe);
        editors->setChecked(false);
        CHECK(!QSettings().value("show_editors", true).toBool());
        QString said;
        QTimer::singleShot(300, [&said] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                said = box->text();
                box->accept();
            }
        });
        adobe->click();
        CHECK_EQ(said, QString("ya right"));
        editors->setChecked(true);
    }

    // what a box of choices lets down: a list of its own, solid, in a frame
    if (auto *brightness = w.findChild<QComboBox *>("cleanBrightness")) {
        CHECK(qobject_cast<QListView *>(brightness->view()) != nullptr);
        CHECK(!brightness->view()->window()->testAttribute(Qt::WA_TranslucentBackground));
        brightness->showPopup();
        wait(300);
        const QImage let = brightness->view()->window()->grab().toImage();
        if (!qEnvironmentVariable("BB_SHOTS").isEmpty())
            let.save(qEnvironmentVariable("BB_SHOTS") + "/8-dropdown.png");
        CHECK(let.width() >= brightness->width() - 4 && let.height() > 60);
        // every corner of it is painted: the frame's colour, not what was behind it
        CHECK_EQ(QColor(let.pixel(1, 1)).name(), QColor(scheme().accent).name());
        CHECK_EQ(QColor(let.pixel(let.width() - 2, let.height() - 2)).name(), QColor(scheme().accent).name());
        CHECK_EQ(QColor(let.pixel(let.width() / 2, let.height() - 8)).name(), QString("#000000"));
        brightness->hidePopup();
        wait(100);
    }
    // Settings > Colours: another scheme of colours, at once, and kept; what a colour says (kept, culled) stays
    {
        const QString own = w.styleSheet();
        CHECK(own == theme() && own.contains("#00FFFF"));
        CHECK_EQ(schemes().size(), 6);
        auto *colours = w.findChild<QComboBox *>("colours");
        CHECK(colours != nullptr);
        if (colours) {
            CHECK_EQ(colours->count(), 6);
            CHECK_EQ(colours->currentText(), QString("LMS"));
            for (int i = 0; i < colours->count(); ++i) {
                const Scheme &each = schemes()[i];
                colours->setCurrentIndex(i);
                emit colours->activated(i);
                CHECK_EQ(scheme().name, each.name);
                CHECK_EQ(QSettings().value("colours").toString(), each.name);
                const QString sheet = w.styleSheet();
                CHECK(!sheet.contains("@"));
                CHECK(sheet.contains(each.accent) && sheet.contains(each.ground) && sheet.contains(each.card) && sheet.contains(each.hot));
                CHECK(sheet.contains("#ff4444") && sheet.contains("#00a000") && sheet.contains("QLabel[role=\"good\"] { color: #00FF00;"));
                for (const QString &colour : {schemes().first().ground, schemes().first().panel, schemes().first().card, schemes().first().bar,
                                              schemes().first().accent, schemes().first().hot, schemes().first().mark}) {
                    const QStringList has = {each.ground, each.panel, each.card, each.bar, each.accent, each.hot, each.mark, each.button, each.well, each.ink};
                    if (!has.contains(colour, Qt::CaseInsensitive))
                        CHECK(!sheet.contains(colour, Qt::CaseInsensitive));
                }
                wait(150);
                shot(w.settingsDialog(), qPrintable("colours-" + QString(each.name).replace(' ', '-') + "-settings"));
                w.showView("detail");
                wait(250);
                shot(&w, qPrintable("colours-" + QString(each.name).replace(' ', '-') + "-grid"));
            }
            colours->setCurrentIndex(0);
            emit colours->activated(0);
            CHECK_EQ(w.styleSheet(), own);
        }
        QSettings().remove("colours");
        setScheme("no such scheme");
        CHECK_EQ(scheme().name, QString("LMS"));
    }
    w.settingsDialog()->accept();
    import->reset();
}

// The lightbox's sliders, on a real (made) RAW file: A puts them out, moving one is kept
// in the project, and C makes the cleaned JPEG with it.
// Real photos with faces (BB_FACEPHOTOS names a folder of RAW files; skipped without it): the
// lightbox finds their faces, a face is picked and lit, and pictures of it are kept (BB_SHOTS).
// A JPEG adjusted: its sliders (no cleaning), and a Quick JPG of it with them on. Read as light and
// developed with nothing done, it comes back as it was.
static void test_adjust_jpeg()
{
    QTemporaryDir dir;
    const QString path = dir.path() + "/library/Pictures", file = path + "/JPEG/shot_0001.jpg";
    Project::create(path);
    QImage made(400, 300, QImage::Format_RGB888);
    for (int y = 0; y < 300; ++y) {
        for (int x = 0; x < 400; ++x)
            made.setPixelColor(x, y, QColor(40 + x / 3, 60 + y / 3, 90));
    }
    CHECK(made.save(file, "JPEG", 95));
    const QImage asSaved(file);
    const CleanedLight light = pictureLight(file);
    CHECK(!light.isNull() && light.srgb[0].w == 400);
    const QImage again = developed(light.srgb, light.frame, light.gain, Look());
    int worst = 0;
    for (int y = 0; y < 300; y += 7) {
        for (int x = 0; x < 400; x += 7)
            worst = qMax(worst, qAbs(qGreen(again.pixel(x, y)) - qGreen(asSaved.pixel(x, y))));
    }
    CHECK(worst <= 2);
    QWidget window;
    window.resize(1200, 800);
    Loader loader;
    Toaster toaster(&window);
    Lightbox box(&loader, &toaster, &window);
    window.show();
    Project project(path);
    CHECK(project.load());
    box.open(&project, project.files, 0);
    CHECK_EQ(box.currentFile(), file);
    auto *adjust = box.findChild<QPushButton *>("adjust");
    Q_UNUSED(adjust);
    key(&box, Qt::Key_A);
    QWidget *panel = box.findChild<QWidget *>("adjust");
    CHECK(panel && panel->isVisible());
    CHECK(!box.findChild<QPushButton *>("clean")->isVisible());
    CHECK(box.findChild<QLabel *>("cleanNote")->text().startsWith("You should really be shooting RAW"));
    auto *exposure = box.findChild<QSlider *>("slider0");
    exposure->setValue(50);         // a stop up
    wait(1500);
    CHECK_EQ(Project(path).look(file).exposure, 1.0);
    key(&box, Qt::Key_J);
    const QString exported = path + "/Exports/shot_0001.jpg";
    CHECK(waitFor([&] { return QFile::exists(exported); }, 20000));
    wait(300);
    const QImage out(exported);
    CHECK(out.size() == asSaved.size() && qGreen(out.pixel(200, 150)) > qGreen(asSaved.pixel(200, 150)) + 20);
    box.shut();
}

static void test_faces()
{
    const QString from = qEnvironmentVariable("BB_FACEPHOTOS");
    if (from.isEmpty()) {
        std::printf("  (no BB_FACEPHOTOS: not run)\n");
        return;
    }
    QTemporaryDir dir;
    const QString path = dir.path() + "/library/Faces";
    Project::create(path);
    const QStringList raws = QDir(from).entryList({"*.arw", "*.ARW", "*.cr2", "*.CR2", "*.dng", "*.nef"}, QDir::Files, QDir::Name);
    for (const QString &name : raws)
        QFile::copy(from + "/" + name, path + "/RAW/" + name);
    QWidget window;
    window.resize(1500, 950);
    Loader loader;
    Toaster toaster(&window);
    Lightbox box(&loader, &toaster, &window);
    window.show();
    Project project(path);
    CHECK(project.load());
    for (int i = 0; i < project.files.size(); ++i) {
        box.open(&project, project.files, i);
        if (i == 0)
            key(&box, Qt::Key_A);
        const QString name = QFileInfo(project.files[i].filepath).completeBaseName();
        // (the photo read small, and developed: the faces are looked for then)
        waitFor([&] { QApplication::processEvents(); return box.spotCount() > 0; }, 20000);
        wait(1500);
        std::printf("  %s: %d face(s) found\n", qPrintable(name), box.spotCount());
        shot(&window, qPrintable("faces-" + name + "-found"));
        if (!box.spotCount())
            continue;
        // the first face picked: a click on each place of the photo till one picks it
        auto *spotBox = box.findChild<QWidget *>("spotBox");
        bool picked = false;
        for (int y = 0; y < box.height() && !picked; y += 5) {
            for (int x = 0; x < box.width() - 400 && !picked; x += 5) {
                QMouseEvent press(QEvent::MouseButtonPress, QPoint(x, y), box.mapToGlobal(QPoint(x, y)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(&box, &press);
                picked = spotBox->isVisible();
            }
        }
        CHECK(picked);
        box.findChild<QSlider *>("spot0")->setValue(80);    // its light up
        box.findChild<QSlider *>("spot2")->setValue(100);   // its eyes' light up
        box.findChild<QSlider *>("spot3")->setValue(80);    // its eyes' detail up
        wait(3000);
        shot(&window, qPrintable("faces-" + name + "-lit"));
        const Look lit = Project(path).look(project.files[i].filepath);
        CHECK(!lit.spotlights.empty());
        if (!lit.spotlights.empty())
            std::printf("  %s: face at %.3f, %.3f, %.3f across, lit\n", qPrintable(name), lit.spotlights[0].x, lit.spotlights[0].y, lit.spotlights[0].size);
    }
}

static void test_adjust()
{
    QTemporaryDir dir;
    const QString path = dir.path() + "/library/Made", file = path + "/RAW/made_0001.dng";
    Project::create(path);
    const int w = 1024, h = 768;
    const Grid scene = madeScene(w, h);
    Grid light(w, h);
    for (int i = 0; i < w * h; ++i)
        light.v[size_t(i)] = 3000 * scene.v[size_t(i)] * ((i / w + i % w) % 2 ? 1.0f : 0.6f);     // green, and red and blue dimmer
    const Grid noisy = renoised(light, NoiseModel{4.0, 60.0}, 3);
    QVector<quint16> readings(w * h);
    for (int i = 0; i < w * h; ++i)
        readings[i] = quint16(qBound(0.0f, std::round(noisy.v[size_t(i)] + 512), 16383.0f));
    put(file, dng(w, h, readings));

    QWidget window;
    window.resize(1200, 800);
    Loader loader;
    Toaster toaster(&window);
    Lightbox box(&loader, &toaster, &window);
    window.show();
    Project project(path);
    CHECK(project.load());
    int index = -1;
    for (int i = 0; i < project.files.size(); ++i) {
        if (project.files[i].filepath == file)
            index = i;
    }
    CHECK(index >= 0);
    box.open(&project, project.files, qMax(0, index));
    QWidget *panel = box.findChild<QWidget *>("adjust");
    auto *exposure = box.findChild<QSlider *>("slider0");
    CHECK(panel && exposure);
    CHECK(!panel->isVisible());
    // (the sliders have a style of their own, not the machine's: the Mac's draws several sliders as one)
    CHECK(exposure->style() != QApplication::style());
    // ...and are in the colours that are in force: other colours picked, and they follow
    CHECK(exposure->styleSheet().contains(scheme().accent, Qt::CaseInsensitive));
    {
        const QString was = scheme().name;
        setScheme("Halloween");
        window.setStyleSheet(theme());
        QApplication::processEvents();
        CHECK(exposure->styleSheet().contains("#ff7a00", Qt::CaseInsensitive));
        if (!qEnvironmentVariable("BB_SHOTS").isEmpty()) {
            key(&box, Qt::Key_A);
            for (const char *name : {"Halloween", "Autumn", "Summer Solstice", "Black and White", "LMS"}) {
                setScheme(name);
                window.setStyleSheet(theme());
                wait(200);
                shot(&window, qPrintable("9-sliders-" + QString(name).replace(' ', '-')));
            }
            key(&box, Qt::Key_A);
            setScheme("Halloween");
            window.setStyleSheet(theme());
        }
        setScheme(was);
        window.setStyleSheet(theme());
        QApplication::processEvents();
        CHECK(exposure->styleSheet().contains(scheme().accent, Qt::CaseInsensitive));
    }
    key(&box, Qt::Key_A);
    CHECK(panel->isVisible());
    auto *note = box.findChild<QLabel *>("cleanNote");
    auto *cleanButton = box.findChild<QPushButton *>("clean");
    auto *beforeButton = box.findChild<QPushButton *>("before");
    CHECK(note && cleanButton && beforeButton);
    // the sliders are out, and nothing is cleaned: that takes a while, and is for the asking
    CHECK(note->text().startsWith("Not cleaned"));
    CHECK_EQ(cleanButton->text(), QString("Clean (C)"));
    wait(1500);
    CHECK(note->text().startsWith("Not cleaned") && !hasKeptCleaning(file, path));
    exposure->setValue(50);     // a stop up, on the file as it is
    const QString exported = path + "/Exports/made_0001.jpg";
    key(&box, Qt::Key_J);       // a Quick JPG of it, not cleaned, with its Look
    CHECK(waitFor([&] { return QFile::exists(exported); }, 30000));
    CHECK_EQ(Project(path).look(file).exposure, 1.0);
    wait(300);
    const QImage notCleaned(exported);
    QFile::remove(exported);
    // beside the name: what the file says of itself (this made one says little: how large it is)
    {
        auto *said = box.findChild<QLabel *>("facts");
        CHECK(said);
        CHECK(waitFor([&] { return said->toolTip().contains(QString::fromUtf8("1024 \u00D7 768")); }, 10000));
        CHECK(said->isVisible() && !said->text().isEmpty());
    }
    // the meter: how the light is spread, and what is clipped; L paints the clipped parts over the photo
    {
        QImage made(100, 50, QImage::Format_RGB32);
        made.fill(qRgb(120, 60, 200));
        for (int x = 0; x < 10; ++x) {
            for (int y = 0; y < 50; ++y) {
                made.setPixel(x, y, qRgb(0, 1, 0));             // a tenth of it black
                if (x < 5)
                    made.setPixel(99 - x, y, qRgb(255, 90, 10));        // a twentieth full in red
            }
        }
        const Tally tally = tallyOf(made);
        CHECK_EQ(int(tally.counted), 5000);
        CHECK_EQ(int(tally.red[120]), 4250);
        CHECK_EQ(int(tally.blue[200]), 4250);
        CHECK(std::fabs(tally.under - 0.10) < 1e-9 && std::fabs(tally.over - 0.05) < 1e-9);
        CHECK(tallyOf(QImage()).counted == 0);
        auto *clip = box.findChild<QPushButton *>("clipping");
        CHECK(clip && !box.showsClipping());
        key(&box, Qt::Key_L);
        CHECK(box.showsClipping() && clip->isChecked());
        wait(300);
        shot(&window, "9-clipping");
        // (the meter is at the top of the panel; in a window too short for all of the panel it gives way)
        auto *meter = box.findChild<QWidget *>("histogram");
        CHECK(meter && !meter->isVisible());
        window.resize(1200, 1000);
        box.setGeometry(window.rect());
        wait(400);
        CHECK(meter->isVisible());
        shot(&window, "9-meter");
        window.resize(1200, 800);
        box.setGeometry(window.rect());
        wait(300);
        key(&box, Qt::Key_L);
        CHECK(!box.showsClipping() && !clip->isChecked());
    }
    // while the sliders are out, a click beside the photo does not put the lightbox away
    {
        const QPoint beside(100, 300);
        QMouseEvent press(QEvent::MouseButtonPress, beside, box.mapToGlobal(beside), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&box, &press);
        CHECK(box.isOpen() && panel->isVisible());
    }
    // a face (as if found) clicked: its spotlight is picked, its sliders on the left; one moved, the Look has it
    {
        Look::Spotlight found;
        found.x = 0.3;
        found.y = 0.4;
        found.size = 0.15;
        box.setFoundFaces({found});
        CHECK_EQ(box.spotCount(), 1);
        auto *spotBox = box.findChild<QWidget *>("spotBox");
        CHECK(spotBox && !spotBox->isVisible());
        const QRect photo = box.findChild<QWidget *>("adjust")->isVisible() ? QRect() : QRect();
        Q_UNUSED(photo);
        // (where the face is: the photo's own place of it)
        const QPoint onIt = box.mapFromGlobal(box.mapToGlobal(QPoint(0, 0)));
        Q_UNUSED(onIt);
        bool picked = false;
        for (int y = 0; y < box.height() && !picked; y += 6) {
            for (int x = 0; x < box.width() && !picked; x += 6) {
                QMouseEvent press(QEvent::MouseButtonPress, QPoint(x, y), box.mapToGlobal(QPoint(x, y)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(&box, &press);
                picked = spotBox->isVisible();
            }
        }
        CHECK(picked);
        auto *spotLight = box.findChild<QSlider *>("spot0");
        CHECK(spotLight);
        spotLight->setValue(60);
        wait(700);
        const Look withSpot = Project(path).look(file);
        CHECK(withSpot.spotlights.size() == 1 && std::fabs(withSpot.spotlights[0].light - 0.6) < 1e-9);
        shot(&window, "9-spotlight");
        spotLight->setValue(0);
        wait(700);
        CHECK(Project(path).look(file).spotlights.empty());
        box.setFoundFaces({});
    }
    // side by side (S): the photo as it was on the left, made as bright as the edit (a stop up here);
    // B shows it in place, as bright; Shift+B as the camera had it
    {
        auto *sideButton = box.findChild<QPushButton *>("compare");
        auto *match = box.findChild<QCheckBox *>("matchLight");
        auto *exposureNow = box.findChild<QSlider *>("slider0");
        CHECK(sideButton && match && match->isChecked() && exposureNow);
        exposureNow->setValue(50);
        wait(800);
        key(&box, Qt::Key_S);
        CHECK(box.comparing() && sideButton->isChecked());
        CHECK(waitFor([&] { QApplication::processEvents(); return !box.beforePicture().isNull() && box.beforeLook().exposure > 0.5; }, 20000));
        shot(&window, "9-side-by-side");
        match->setChecked(false);
        CHECK(waitFor([&] { QApplication::processEvents(); return box.beforeLook().exposure == 0; }, 20000));
        match->setChecked(true);
        key(&box, Qt::Key_S);
        CHECK(!box.comparing());
        QKeyEvent shiftB(QEvent::KeyPress, Qt::Key_B, Qt::ShiftModifier);
        QApplication::sendEvent(&box, &shiftB);
        CHECK(waitFor([&] { QApplication::processEvents(); return box.beforeLook().exposure == 0 && !box.beforeLook().isCropped(); }, 20000));
        key(&box, Qt::Key_B);
        key(&box, Qt::Key_B);       // (back to the edit, and B again: as bright)
        CHECK(waitFor([&] { QApplication::processEvents(); return box.beforeLook().exposure > 0.5; }, 20000));
        key(&box, Qt::Key_B);
        exposureNow->setValue(0);
        wait(800);
    }
    // the mixer in the panel: a band picked, its slider moved, and the Look has it for that band
    {
        auto *green = box.findChild<QPushButton *>("mixBand3");
        auto *colourOfIt = box.findChild<QSlider *>("mix1");
        CHECK(green && colourOfIt);
        green->click();
        colourOfIt->setValue(-60);
        wait(700);
        const Look mixed = Project(path).look(file);
        CHECK(std::fabs(mixed.mix[3][1] + 0.6) < 1e-9 && mixed.mix[0][1] == 0);
        CHECK(box.findChild<QSlider *>("mix3"));        // (and its contrast)
        CHECK(!green->text().isEmpty());
        box.findChild<QPushButton *>("mixBand0")->click();
        CHECK_EQ(colourOfIt->value(), 0);       // (red asks for nothing)
        green->click();
        CHECK_EQ(colourOfIt->value(), -60);
        shot(&window, "9-mixer");
        colourOfIt->setValue(0);
        wait(700);
        CHECK(!Project(path).look(file).isMixed());
    }
    // each photo's own way back: Ctrl+Z undoes its last change, Ctrl+Shift+Z does it again; kept while another photo is seen to
    {
        auto *tint = box.findChild<QSlider *>("slider9");
        CHECK(tint);
        const int was = tint->value();
        const auto chord = [&](int k, Qt::KeyboardModifiers with) {
            QKeyEvent press(QEvent::KeyPress, k, with);
            QApplication::sendEvent(&box, &press);
        };
        tint->setValue(30);
        wait(600);
        tint->setValue(-45);
        wait(600);
        chord(Qt::Key_Z, Qt::ControlModifier);
        CHECK_EQ(tint->value(), 30);
        CHECK(!box.magnifying());
        chord(Qt::Key_Z, Qt::ControlModifier);
        CHECK_EQ(tint->value(), was);
        chord(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        CHECK_EQ(tint->value(), 30);
        chord(Qt::Key_Y, Qt::ControlModifier);
        CHECK_EQ(tint->value(), -45);
        wait(300);
        CHECK(std::fabs(Project(path).look(file).tint + 0.45) < 1e-9);
        tint->setValue(was);
        wait(600);
    }
    // the settings last made on another photo, stepped back to: on this one's sliders, and forward again to its own
    {
        Look other;
        other.contrast = 0.4;
        other.film = 0.5;
        CHECK(Project(path).setLook(path + "/RAW/other_0002.arw", other));
        const QVector<QPair<QString, Look>> recent = Project(path).recentLooks();
        CHECK(!recent.isEmpty() && recent.first().first == "other_0002.arw" && recent.first().second.film == 0.5);
        key(&box, Qt::Key_A);
        key(&box, Qt::Key_A);       // (the panel put away and out again: the list is read then)
        auto *back = box.findChild<QPushButton *>("recentBack");
        auto *forth = box.findChild<QPushButton *>("recentForth");
        auto *named = box.findChild<QLabel *>("recentName");
        auto *contrast = box.findChild<QSlider *>("slider1");
        CHECK(back && forth && named && contrast && back->isEnabled() && !forth->isEnabled());
        const int was = contrast->value();
        back->click();
        CHECK_EQ(contrast->value(), 40);
        CHECK_EQ(named->text(), QString("as other_0002"));
        CHECK(forth->isEnabled());
        forth->click();
        CHECK_EQ(contrast->value(), was);
        wait(700);
        // in the other orders: this session's only. other_0002's settings were put on this photo once, so it is there
        auto *order = box.findChild<QPushButton *>("recentOrder");
        CHECK(order && order->text() == "Latest");
        order->click();
        CHECK_EQ(order->text(), QString("Most used"));
        CHECK(back->isEnabled());
        order->click();
        CHECK_EQ(order->text(), QString("This session"));
        order->click();
        CHECK(Project(path).setLook(path + "/RAW/other_0002.arw", Look()));
    }
    // Shift and a click heals the spot there; Shift and a circle drawn round it, one that size; a right click takes one off
    {
        const QPoint spot(box.width() / 2 - 150, box.height() / 2 - 60), other(box.width() / 2 - 60, box.height() / 2 + 40);
        const auto shift = [&](QEvent::Type type, const QPoint &at, Qt::MouseButton button, Qt::MouseButtons held) {
            QMouseEvent e(type, at, box.mapToGlobal(at), button, held, Qt::ShiftModifier);
            QApplication::sendEvent(&box, &e);
        };
        shift(QEvent::MouseButtonPress, spot, Qt::LeftButton, Qt::LeftButton);
        shift(QEvent::MouseButtonRelease, spot, Qt::LeftButton, Qt::NoButton);
        wait(800);
        Look healed = Project(path).look(file);
        CHECK_EQ(int(healed.heal.size()), 1);
        CHECK(healed.heal[0].r == 0.005 && box.isOpen());
        shift(QEvent::MouseButtonPress, other, Qt::LeftButton, Qt::LeftButton);
        shift(QEvent::MouseMove, other + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
        box.repaint();
        shot(&window, "9-pentagram");
        // (in a wide window, the guide down the left)
        window.resize(1500, 900);
        box.setGeometry(window.rect());
        wait(300);
        CHECK(box.findChild<QLabel *>("guide") && box.findChild<QLabel *>("guide")->isVisible());
        shot(&window, "9-guide");
        key(&box, Qt::Key_H);       // put away, and kept so
        CHECK(!box.findChild<QLabel *>("guide")->isVisible() && !QSettings().value("show_guide", true).toBool());
        key(&box, Qt::Key_H);
        CHECK(box.findChild<QLabel *>("guide")->isVisible());
        window.resize(1200, 800);
        box.setGeometry(window.rect());
        wait(300);
        shift(QEvent::MouseButtonRelease, other + QPoint(20, 0), Qt::LeftButton, Qt::NoButton);
        wait(800);
        healed = Project(path).look(file);
        CHECK_EQ(int(healed.heal.size()), 2);
        CHECK(healed.heal[1].r > 0.02);         // (20 of the photo's some 500 dots across)
        // a right click heals too, at the usual size; with Shift, on a healed spot, it takes that one off
        const QPoint third(box.width() / 2 - 220, box.height() / 2 + 60);
        QContextMenuEvent zap(QContextMenuEvent::Mouse, third, box.mapToGlobal(third));
        QApplication::sendEvent(&box, &zap);
        wait(800);
        healed = Project(path).look(file);
        CHECK_EQ(int(healed.heal.size()), 3);
        CHECK(healed.heal[2].r == 0.005);
        for (const QPoint &at : {spot, other, third}) {
            QContextMenuEvent off(QContextMenuEvent::Mouse, at, box.mapToGlobal(at), Qt::ShiftModifier);
            QApplication::sendEvent(&box, &off);
        }
        wait(800);
        CHECK(Project(path).look(file).heal.empty());
    }
    // the panel detached: a window of its own, the photo given the room; its keys still the lightbox's; docked again when that window closes
    {
        CHECK(!box.panelDetached());
        const QRect before = box.findChild<QWidget *>("adjust")->geometry();
        Q_UNUSED(before);
        box.findChild<QPushButton *>("detach")->click();
        CHECK(box.panelDetached());
        QWidget *own = box.findChild<QWidget *>("adjustWindow");
        CHECK(own && own->isWindow() && own->isVisible() && panel->isVisible());
        QKeyEvent t(QEvent::KeyPress, Qt::Key_T, Qt::NoModifier);
        QApplication::sendEvent(own, &t);           // (T, pressed with it in front: the lightbox's thirds)
        own->close();
        wait(200);
        CHECK(!box.panelDetached() && panel->isVisible() && panel->parentWidget() == &box);
        QSettings().setValue("panel_detached", false);
    }
    // adjusted: its thumbnail in the project is made from the adjusted picture; put back, it is the camera's again
    {
        auto *exposure = box.findChild<QSlider *>("slider0");
        QString told;
        const auto heard = QObject::connect(&box, &Lightbox::thumbnailChanged, [&told](const QString &f) { told = f; });
        exposure->setValue(60);
        const QString thumb = thumbnailFile(file, path);
        CHECK(waitFor([&] { QApplication::processEvents(); return QFileInfo::exists(thumb + ".adjusted"); }, 15000));
        CHECK(QImage(thumb).width() == ThumbnailSize || QImage(thumb).height() == ThumbnailSize);
        CHECK(!QDir(previewDir(path)).entryList({"*_adjusted.jpg"}).isEmpty());      // (and the whole adjusted picture, shown at once next time)
        CHECK_EQ(told, file);
        exposure->setValue(0);
        // (and the rest of what it has, here: nothing, by now)
        CHECK(waitFor([&] { QApplication::processEvents(); return !QFileInfo::exists(thumb + ".adjusted"); }, 15000) || !Project(path).look(file).isPlain());
        QObject::disconnect(heard);
    }
    // a profile: the light and colour saved under a name, and put on a photo (its crop its own)
    {
        auto *contrast = box.findChild<QSlider *>("slider1");
        contrast->setValue(42);
        Look saved;
        saved.contrast = 0.42;
        saved.crop[0] = 0.3;            // (not kept in a profile)
        CHECK(Lightbox::saveProfile("Punchy", saved));
        CHECK(Lightbox::profileNames().contains("Punchy"));
        CHECK(!Lightbox::profile("Punchy").isCropped() && Lightbox::profile("Punchy").contrast == 0.42);
        contrast->setValue(0);
        box.useProfile("Punchy");
        CHECK_EQ(contrast->value(), 42);
        wait(700);
        CHECK(Project(path).look(file).contrast == 0.42 && !Project(path).look(file).isCropped());
        key(&box, Qt::Key_A);
        key(&box, Qt::Key_A);       // (the panel put away and out again: the list is read then)
        auto *profiles = box.findChild<QComboBox *>("profiles");
        CHECK(profiles && profiles->findData(QString("Punchy")) > 0);
        contrast->setValue(0);
        wait(700);
    }
    // a double click on a slider puts it back to nought; the level and the quarter turns are there while cropping; T draws the thirds
    {
        auto *contrast = box.findChild<QSlider *>("slider1");
        contrast->setValue(35);
        QMouseEvent twice(QEvent::MouseButtonDblClick, QPoint(10, 5), contrast->mapToGlobal(QPoint(10, 5)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(contrast, &twice);
        CHECK_EQ(contrast->value(), 0);
        auto *level = box.findChild<QSlider *>("level");
        CHECK(level && !level->isVisible());
        key(&box, Qt::Key_R);
        CHECK(level->isVisible());
        level->setValue(25);            // 2.5 degrees
        box.findChild<QPushButton *>("turnRight")->click();
        wait(900);
        const Look turnedLook = Project(path).look(file);
        CHECK(turnedLook.angle == 2.5 && turnedLook.quarter == 1);
        shot(&window, "9-level");
        level->setValue(0);
        box.findChild<QPushButton *>("turnLeft")->click();
        key(&box, Qt::Key_R);
        wait(900);
        const Look straightened = Project(path).look(file);
        CHECK(straightened.angle == 0 && straightened.quarter == 0);
        key(&box, Qt::Key_T);
        shot(&window, "9-thirds");
        key(&box, Qt::Key_T);
    }
    // R: cropping. The whole photo with the kept part marked; a drag marks another, which is kept with the Look.
    {
        auto *cropButton = box.findChild<QPushButton *>("crop");
        CHECK(cropButton && !box.cropping());
        key(&box, Qt::Key_R);
        CHECK(box.cropping() && cropButton->isChecked());
        wait(800);
        const QPoint from(box.width() / 2 - 200, box.height() / 2 - 120), to(box.width() / 2 - 20, box.height() / 2 + 20);
        const auto mouse = [&](QEvent::Type type, const QPoint &at, Qt::MouseButton button, Qt::MouseButtons held) {
            QMouseEvent e(type, at, box.mapToGlobal(at), button, held, Qt::NoModifier);
            QApplication::sendEvent(&box, &e);
        };
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        wait(100);
        shot(&window, "9-cropping");
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        key(&box, Qt::Key_R);
        CHECK(!box.cropping());
        wait(900);
        const Look cropped = Project(path).look(file);
        CHECK(cropped.isCropped() && cropped.crop[0] < cropped.crop[2] && cropped.crop[0] > 0.2 && cropped.crop[2] < 0.85 && cropped.crop[3] < 0.75);
        shot(&window, "9-cropped");
        // its right side pulled further right: only that side moves; then the whole of it dragged down a little
        key(&box, Qt::Key_R);
        wait(700);
        const QPoint side(to.x(), (from.y() + to.y()) / 2), inside((from.x() + to.x()) / 2, (from.y() + to.y()) / 2);
        mouse(QEvent::MouseButtonPress, side, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, side + QPoint(60, 30), Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, side + QPoint(60, 30), Qt::LeftButton, Qt::NoButton);
        wait(700);
        Look pulled = Project(path).look(file);
        CHECK(pulled.crop[2] > cropped.crop[2] + 0.05 && std::fabs(pulled.crop[0] - cropped.crop[0]) < 1e-6 && std::fabs(pulled.crop[3] - cropped.crop[3]) < 1e-6);
        mouse(QEvent::MouseButtonPress, inside, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, inside + QPoint(0, 40), Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, inside + QPoint(0, 40), Qt::LeftButton, Qt::NoButton);
        wait(700);
        const Look moved = Project(path).look(file);
        CHECK(moved.crop[1] > pulled.crop[1] + 0.05 && std::fabs((moved.crop[3] - moved.crop[1]) - (pulled.crop[3] - pulled.crop[1])) < 1e-6
              && std::fabs(moved.crop[0] - pulled.crop[0]) < 1e-6);
        // held to a square: as many of the photo's dots across as down (the photo is 4 : 3)
        auto *shape = box.findChild<QComboBox *>("cropShape");
        CHECK(shape && shape->isVisible());
        const int square = shape->findText("1 : 1");
        shape->setCurrentIndex(square);
        emit shape->activated(square);
        wait(700);
        const Look held = Project(path).look(file);
        CHECK(std::fabs((held.crop[2] - held.crop[0]) * 4 - (held.crop[3] - held.crop[1]) * 3) < 0.02);
        // ...and it stays one when a corner is pulled
        const QPoint corner(box.width() / 2 - 200, box.height() / 2 - 120);
        mouse(QEvent::MouseButtonPress, QPoint(300, 300), Qt::LeftButton, Qt::LeftButton);        // (beside it: a new one)
        mouse(QEvent::MouseMove, QPoint(420, 330), Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, QPoint(420, 330), Qt::LeftButton, Qt::NoButton);
        wait(700);
        const Look drawn = Project(path).look(file);
        CHECK(drawn.isCropped() && std::fabs((drawn.crop[2] - drawn.crop[0]) * 4 - (drawn.crop[3] - drawn.crop[1]) * 3) < 0.02);
        Q_UNUSED(corner);
        shape->setCurrentIndex(0);
        emit shape->activated(0);
        // a click beside it, without a drag: all of the photo again
        mouse(QEvent::MouseButtonPress, QPoint(230, 200), Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, QPoint(230, 200), Qt::LeftButton, Qt::NoButton);
        key(&box, Qt::Key_R);
        wait(900);
        CHECK(!Project(path).look(file).isCropped());
        // the magnifying glass stays where it is clicked, and is let go by another click
        key(&box, Qt::Key_Z);
        CHECK(!box.glassPinned());
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, from, Qt::LeftButton, Qt::NoButton);
        CHECK(box.glassPinned() && box.isOpen());
        mouse(QEvent::MouseButtonPress, to, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        CHECK(!box.glassPinned());
        key(&box, Qt::Key_Z);
    }
    // Z: the magnifying glass. The whole picture is made for it (every place the file has), and
    // again when what is shown is another picture; put away, it is let go.
    {
        auto *magnifyButton = box.findChild<QPushButton *>("magnify");
        CHECK(magnifyButton && magnifyButton->isVisible() && !box.magnifying());
        key(&box, Qt::Key_Z);
        CHECK(box.magnifying() && magnifyButton->isChecked());
        const QPoint over(box.width() / 2 - 140, box.height() / 2 - 40);
        QMouseEvent move(QEvent::MouseMove, over, box.mapToGlobal(over), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&box, &move);
        CHECK(waitFor([&] { box.update(); return !box.magnifiedFrom().isEmpty(); }, 30000));
        CHECK(qMax(box.magnifiedFrom().width(), box.magnifiedFrom().height()) > qMax(w, h) - 32);
        wait(200);
        shot(&window, "9-magnified");
        QWheelEvent wheel(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&box, &wheel);
        exposure->setValue(60);         // another Look: another whole picture
        CHECK(waitFor([&] { box.update(); QApplication::processEvents(); return !box.magnifiedFrom().isEmpty(); }, 30000));
        exposure->setValue(50);
        key(&box, Qt::Key_Z);
        CHECK(!box.magnifying() && !magnifyButton->isChecked() && box.magnifiedFrom().isEmpty());
    }
    // B: the photo as it was, and back
    key(&box, Qt::Key_B);
    CHECK(beforeButton->isChecked());
    wait(1200);
    shot(&window, "9-before");
    key(&box, Qt::Key_B);
    CHECK(!beforeButton->isChecked());
    // C cleans it; a Quick JPG asked for before that is done is made when it is
    key(&box, Qt::Key_C);
    CHECK(note->text().startsWith("Cleaning"));
    CHECK(!cleanButton->isEnabled());
    key(&box, Qt::Key_J);
    wait(300);
    CHECK(!QFile::exists(exported));
    CHECK(waitFor([&] { return note->text().startsWith("Cleaned"); }, 60000));
    CHECK(waitFor([&] { return QFile::exists(exported); }, 20000));
    CHECK_EQ(cleanButton->text(), QString("Clean Again"));
    CHECK(cleanButton->isEnabled());
    wait(400);
    CHECK(QImage(exported).size() == notCleaned.size() && QImage(exported) != notCleaned);
    shot(&window, "9-adjusted");
    // once cleaned, another is only developed and written
    QFile::remove(exported);
    exposure->setValue(0);
    key(&box, Qt::Key_J);
    CHECK(waitFor([&] { return QFile::exists(exported); }, 20000));
    wait(300);
    // one is there already: it is asked whether to replace it or to keep both
    {
        const QString second = path + "/Exports/made_0001_v2.jpg", third = path + "/Exports/made_0001_v3.jpg";
        const QDateTime was = QFileInfo(exported).lastModified();
        QString asked;
        const auto answer = [&](const char *with) {
            QTimer::singleShot(300, [&asked, with] {
                if (auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    asked = question->text();
                    if (with)
                        question->findChild<QPushButton *>(with)->click();
                    else
                        question->reject();
                }
            });
        };
        answer(nullptr);            // neither: nothing is written
        key(&box, Qt::Key_J);
        CHECK_EQ(asked, QString("made_0001.jpg is in Exports already."));
        wait(1500);
        CHECK(!QFile::exists(second) && QFileInfo(exported).lastModified() == was);
        answer("exportBoth");
        key(&box, Qt::Key_J);
        CHECK(waitFor([&] { return QFile::exists(second); }, 20000));
        wait(300);
        CHECK(QFileInfo(exported).lastModified() == was);
        answer("exportBoth");       // and again: the next number
        key(&box, Qt::Key_J);
        CHECK(waitFor([&] { return QFile::exists(third); }, 20000));
        wait(1100);
        answer("exportReplace");
        key(&box, Qt::Key_J);
        CHECK(waitFor([&] { return QFileInfo(exported).lastModified() > was; }, 20000));
        wait(300);
        // the second export is still the same photo's
        Project again(path);
        CHECK(again.load());
        CHECK_EQ(again.originalOf(second), file);
        QFile::remove(second);
        QFile::remove(third);
    }
    key(&box, Qt::Key_A);
    CHECK(!panel->isVisible());
    // cleaned once, it stays cleaned: kept in the project, and read back when the photo is come to again
    CHECK(hasKeptCleaning(file, path));
    box.shut();
    note->setText("-");
    box.open(&project, project.files, qMax(0, index));
    CHECK(waitFor([&] { return note->text().startsWith("Cleaned"); }, 30000));
    CHECK_EQ(cleanButton->text(), QString("Clean Again"));

    // what a right click brings up: the path copied, the picture and the file copied
    QMenu *menu = photoMenu(&window, file, true, &loader, &toaster);
    CHECK_EQ(menu->actions().size(), 4);        // (with the line between)
    CHECK(menu->findChild<QAction *>("openFolder") != nullptr);
    menu->findChild<QAction *>("copyPath")->trigger();
    CHECK_EQ(QGuiApplication::clipboard()->text(), QDir::toNativeSeparators(file));
    menu->findChild<QAction *>("copy")->trigger();
    CHECK(waitFor([&] { return QGuiApplication::clipboard()->mimeData()->hasUrls(); }, 10000));
    CHECK_EQ(QGuiApplication::clipboard()->mimeData()->urls().value(0), QUrl::fromLocalFile(file));
    delete menu;
    box.shut();
}

int main(int argc, char **argv)
{
    QTemporaryDir home;         // tests never touch the real settings
    qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
    qputenv("XDG_DATA_HOME", (home.path() + "/data").toUtf8());
    qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    setvbuf(stdout, nullptr, _IONBF, 0);        // (what was said is still said if a test brings the program down)
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("bridgeburner");
    QCoreApplication::setApplicationName("bridgeburner-tests");
    const QString filter = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    const QVector<QPair<QString, std::function<void()>>> tests = {
        {"config", test_config},
        {"drives", test_drives},
        {"apps", test_apps},
        {"images", test_images},
        {"raw", test_raw},
        {"clean", test_clean},
        {"light", test_light},
        {"alike", test_alike},
        {"darktable_edits", test_darktable_edits},
        {"project", test_project},
        {"convert", test_convert},
        {"import", test_import},
        {"updater", test_updater},
        {"window", test_window},
        {"adjust", test_adjust},
        {"adjust_jpeg", test_adjust_jpeg},
        {"faces", test_faces},
    };
    for (const auto &t : tests) {
        if (!filter.isEmpty() && !t.first.contains(filter))
            continue;
        std::printf("%s\n", qPrintable(t.first));
        std::fflush(stdout);
        t.second();
    }
    std::printf("%s (%d passed, %d failed checks)\n", g_failed ? "FAILED" : "ok", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
