// A project: a folder in the library with RAW, JPEG, Video and Other in it,
// and a .metadata.json that says which files were culled and which kept. The
// files and folders are the ones the Python Bridge Burner made: either can
// open the other's projects.
#pragma once

#include "config.h"
#include "light.h"

#include <QHash>
#include <QDateTime>
#include <QJsonObject>
#include <QVector>

#include <functional>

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
    bool markAll(const QStringList &filenames, bool culled);    // every one of them culled, or kept: written once
    // Whether each of these files is culled, kept or neither, as the project has it now; and put back so
    enum class Mark { None, Culled, Kept };
    QHash<QString, Mark> marksOf(const QStringList &filenames) const;
    bool setMarksOf(const QHash<QString, Mark> &marks);
    bool setLookAlikes(const QJsonObject &lookAlikes);       // the sets of look-alikes found ("look_alikes")
    // The metadata as it is on disk now, changed by `change`, written back, and kept here: false if it could not be written
    bool editMetadata(const std::function<void(QJsonObject &)> &change);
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
    // A full-size JPEG in Exports, "x.jpg", of the photo as it now is. Takes a while. "": it failed.
    // A RAW file that was cleaned here (clean.h) or had its light and colour set (light.h)
    // is developed here, cleaned if it was and with its Look: what was done to it is kept
    // with the file, so there is nothing to do again. If the settings ask for it, another
    // is put beside it with the original on the left: "x_sidebyside.jpg". A RAW file nothing
    // was done to here is darktable's to develop (with what was edited there), or, on a
    // machine without darktable, developed here as it is.
    // held: the file's cleaned light (clean.h), if the caller has it: then it is not read again.
    // as: where to write it, if not where quickJpgPath() says.
    // glass: a magnifying glass to be drawn into it, as it was held on the screen (a RAW file only).
    struct Glass {
        double x = 0, y = 0;    // its middle, as shares of the picture (0 to 1 across and down)
        double wide = 0;        // its radius, as a share of the picture's width (0: none)
        double from = 0;        // the radius of what it shows, in the picture's own dots
    };
    QString quickJpg(const QString &filepath, QString *error, const struct CleanedLight *held = nullptr, const QString &as = QString(),
                     const Glass *glass = nullptr) const;
    // Where a Quick JPG of the file goes: Exports/x.jpg. another: beside the one that is
    // there already, as the first of x_v2.jpg, x_v3.jpg... that is not there yet.
    QString quickJpgPath(const QString &filepath, bool another = false) const;
    // The project's own file that an export was made from: Exports/x.jpg and x_sidebyside.jpg
    // (and the x_clean.jpg and x_clean_sidebyside.jpg that used to be made) are all of x,
    // the RAW one if there are several. "": none here is.
    QString originalOf(const QString &exportPath) const;
    // What a photo's light and colour are set to (light.h), kept in the project's metadata by the file's name.
    Look look(const QString &filepath) const;
    bool setLook(const QString &filepath, const Look &look) const;
    // The Looks that were last changed, the latest first: each file's name, and its Look.
    QVector<QPair<QString, Look>> recentLooks() const;
    // A photo was looked at in the lightbox, for so long: when, and how long in all, is kept
    // with the project ("looked" in its metadata, by the file's name there).
    bool noteLooked(const QString &filename, double seconds) const;
    struct Looked {
        QString at;             // when last, as ISO says it ("": never)
        double seconds = 0;     // in all
    };
    QHash<QString, Looked> looked() const;

private:
    QString m_path;
};

}  // namespace bb
