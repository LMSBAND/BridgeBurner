// What Bridge Burner goes by: which files are what, the folders a project is
// made of, and where the library (the folder of projects) is.
#pragma once

#include <QString>
#include <QStringList>

namespace bb {

extern const QStringList kSubdirs;      // RAW, JPEG, Video, Other: what a project is made of
extern const char *const kExportsDir;   // Exports: the Quick JPGs
extern const char *const kMetadataFile; // .metadata.json: what the project says of its photos
extern const char *const kGimpDir;      // .gimp_temp: the TIFFs made for GIMP, and its projects
enum { ThumbnailSize = 300, ThumbnailQuality = 85, PreviewMax = 2000, PreviewQuality = 90, ExportQuality = 95 };

enum class FileType { Image, Raw, Video, Other };
bool isImageExt(const QString &ext);    // ext: ".jpg", lower case
bool isRawExt(const QString &ext);
bool isVideoExt(const QString &ext);
QString extOf(const QString &filename); // ".jpg", lower case ("" if it has none)
QString stemOf(const QString &filename);
FileType fileType(const QString &filename);
QString typeName(FileType type);        // "image", "raw", "video", "other"

// The library. It is kept in the settings; a machine that had the Python
// Bridge Burner takes its library from that one's .bridge_burner_config.json
// the first time.
QString libraryPath();
bool setLibraryPath(const QString &path, QString *error = nullptr);     // made if it is not there

QString formatSize(qint64 bytes);       // "1.5 GB"

}  // namespace bb
