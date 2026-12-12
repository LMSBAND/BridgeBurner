#include "config.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>

namespace bb {

const QStringList kSubdirs = {"RAW", "JPEG", "Video", "Other"};
const char *const kExportsDir = "Exports";
const char *const kMetadataFile = ".metadata.json";
const char *const kGimpDir = ".gimp_temp";

bool isImageExt(const QString &ext)
{
    static const QSet<QString> exts = {".jpg", ".jpeg", ".png", ".gif", ".bmp", ".tiff", ".tif", ".webp"};
    return exts.contains(ext);
}

bool isRawExt(const QString &ext)
{
    static const QSet<QString> exts = {".arw", ".cr2", ".cr3", ".nef", ".orf", ".raf", ".rw2", ".dng", ".raw"};
    return exts.contains(ext);
}

bool isVideoExt(const QString &ext)
{
    static const QSet<QString> exts = {".mp4", ".mov", ".avi", ".mkv", ".mts", ".m2ts"};
    return exts.contains(ext);
}

QString extOf(const QString &filename)
{
    const QString name = filename.section('/', -1);
    const int dot = name.lastIndexOf('.');
    return dot > 0 ? name.mid(dot).toLower() : QString();
}

QString stemOf(const QString &filename)
{
    const QString name = filename.section('/', -1);
    const int dot = name.lastIndexOf('.');
    return dot > 0 ? name.left(dot) : name;
}

FileType fileType(const QString &filename)
{
    const QString ext = extOf(filename);
    return isImageExt(ext) ? FileType::Image : isRawExt(ext) ? FileType::Raw : isVideoExt(ext) ? FileType::Video : FileType::Other;
}

QString typeName(FileType type)
{
    switch (type) {
    case FileType::Image: return "image";
    case FileType::Raw: return "raw";
    case FileType::Video: return "video";
    default: return "other";
    }
}

// The library the Python Bridge Burner had, if this machine had one: its
// config file was kept in its own folder (and, before that, in Documents).
static QString earlierLibrary()
{
    QStringList places;
    QDir dir(QCoreApplication::applicationDirPath());
    for (int up = 0; up < 5; ++up) {
        places << dir.filePath(".bridge_burner_config.json");
        if (!dir.cdUp())
            break;
    }
    places << QDir::home().filePath("BridgeBurner/.bridge_burner_config.json")
           << QDir::home().filePath("Documents/photo_organizer/.bridge_burner_config.json");
    for (const QString &place : places) {
        QFile f(place);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QString path = QJsonDocument::fromJson(f.readAll()).object().value("library_path").toString();
        if (!path.isEmpty())
            return path;
    }
    return QString();
}

QString libraryPath()
{
    QSettings settings;
    QString path = settings.value("library_path").toString();
    if (path.isEmpty()) {
        path = earlierLibrary();
        if (path.isEmpty()) {       // a machine that never had one: it gets one, in Pictures
            path = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/BridgeBurner";
            QDir().mkpath(path);
        }
        settings.setValue("library_path", path);
    }
    return QDir::cleanPath(path);
}

bool setLibraryPath(const QString &path, QString *error)
{
    const QString clean = QDir::cleanPath(path);
    if (!QDir().mkpath(clean)) {
        if (error)
            *error = QStringLiteral("Cannot create directory: %1").arg(clean);
        return false;
    }
    if (!QFileInfo(clean).isDir()) {
        if (error)
            *error = QStringLiteral("Path is not a directory");
        return false;
    }
    QSettings().setValue("library_path", clean);
    return true;
}

QString formatSize(qint64 bytes)
{
    static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    double size = bytes;
    int unit = 0;
    while (size >= 1024 && unit < 4) {
        size /= 1024;
        ++unit;
    }
    return unit == 0 ? QStringLiteral("%1 B").arg(bytes) : QStringLiteral("%1 %2").arg(size, 0, 'f', size < 10 ? 2 : 1).arg(units[unit]);
}

}  // namespace bb
