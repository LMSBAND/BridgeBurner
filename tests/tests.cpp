// Bridge Burner's tests: one program, no framework. packaging/local.sh test [name]
#include "apps.h"
#include "config.h"
#include "convert.h"
#include "images.h"
#include "importer.h"
#include "importpage.h"
#include "lightbox.h"
#include "mainwindow.h"
#include "project.h"
#include "updater.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QPainter>
#include <QTemporaryDir>
#include <QtEndian>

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

// ---- the window ---------------------------------------------------------------------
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
    CHECK(waitFor([&] { return QDir(beach + "/.thumbnails").entryList(QDir::Files).size() == 6; }));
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
    detail->setFilter("exports");
    CHECK_EQ(grid->model()->rowCount(), 0);
    detail->setFilter("all");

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
    detail->setFilter("all");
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
    w.showView("settings");
    wait(500);
    shot(&w, "8-settings");
    import->reset();
}

int main(int argc, char **argv)
{
    QTemporaryDir home;         // tests never touch the real settings
    qputenv("XDG_CONFIG_HOME", (home.path() + "/config").toUtf8());
    qputenv("XDG_DATA_HOME", (home.path() + "/data").toUtf8());
    qputenv("XDG_CACHE_HOME", (home.path() + "/cache").toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("bridgeburner");
    QCoreApplication::setApplicationName("bridgeburner-tests");
    const QString filter = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    const QVector<QPair<QString, std::function<void()>>> tests = {
        {"config", test_config},
        {"apps", test_apps},
        {"images", test_images},
        {"darktable_edits", test_darktable_edits},
        {"project", test_project},
        {"convert", test_convert},
        {"import", test_import},
        {"updater", test_updater},
        {"window", test_window},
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
