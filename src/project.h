// A project: a folder in the library with RAW, JPEG, Video and Other in it,
// and a .metadata.json that says which files were culled and which kept. The
// files and folders are the ones the Python Bridge Burner made: either can
// open the other's projects.
#pragma once

#include "config.h"

#include <QDateTime>
#include <QJsonObject>
#include <QVector>

namespace bb {

struct FileInfo {
    QString filename;           // as the metadata names it ("Exports/x.jpg" for an export)
    QString displayName;        // what is shown ("": the filename)
    QString filepath;
    QString subdir;
    FileType type = FileType::Other;
    qint64 size = 0;
    QDateTime modified;
    bool canThumbnail = false;
    bool culled = false, kept = false;
    bool hasXcf = false, hasTif = false, hasDarktable = false;     // edited: a GIMP project, a TIFF made for GIMP, darktable history
    bool isExport = false;
    QString shown() const { return displayName.isEmpty() ? filename : displayName; }
};

struct ProjectSummary {
    QString name, path, created, notes;
    int totalFiles = 0, culledCount = 0;
};

QJsonObject loadMetadata(const QString &projectPath);       // (what a new project starts with, if it has none yet)
bool saveMetadata(const QString &projectPath, const QJsonObject &metadata);

class Project
{
public:
    static bool isValid(const QString &path);                               // a folder with at least one of the four in it
    static QVector<ProjectSummary> list(const QString &library);            // by name
    static QStringList mediaFiles(const QString &projectPath);              // full paths
    static bool create(const QString &path);                                // the four folders
    static bool remove(const QString &path, QString *error = nullptr);      // the project and everything in it

    Project() = default;
    explicit Project(const QString &path) : m_path(path) {}
    bool isOpen() const { return !m_path.isEmpty(); }
    QString path() const { return m_path; }
    QString name() const;
    bool load();        // read it again from the folder; false: it is not a project (any more)

    QVector<FileInfo> files;        // by filename
    QVector<FileInfo> exports;      // the Quick JPGs, newest first
    QJsonObject metadata;
    QString notes() const { return metadata.value("notes").toString(); }
    int culledCount() const;
    int keptCount() const;

    bool cull(const QString &filename);
    bool keep(const QString &filename);
    bool setNotes(const QString &notes);
    struct Deleted {
        QStringList deleted;
        QStringList errors;     // "file: why"
    };
    Deleted deleteCulled();

    // ---- GIMP: a RAW goes there as a TIFF darktable makes of it ----------------
    struct GimpChoice {
        QString type;       // "xcf", "tif": one that is there; "rebuild", "convert": make the TIFF (again) from the RAW
        QString path, label;
    };
    // What can be opened for a file. Empty: nothing to choose, the file itself is opened.
    QVector<GimpChoice> gimpChoices(const QString &filepath) const;
    // The TIFF of a RAW, in .gimp_temp, made by darktable-cli unless one is there that is newer than the RAW. Takes a while.
    QString tiffForGimp(const QString &raw, bool rebuild, QString *error) const;
    // A full-size JPEG in Exports (with darktable's edits). Takes a while. "": it failed.
    QString quickJpg(const QString &filepath, QString *error) const;

private:
    QString m_path;
};

}  // namespace bb
