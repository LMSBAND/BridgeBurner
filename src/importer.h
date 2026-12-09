// Getting photos in: looking through a card or a folder, showing what days
// are on it, and copying what was chosen into a project's four folders under
// new names (prefix_0001.arw, ...). GoPro's videos are converted on the way.
#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>

namespace bb {

// Every file under a folder, a folder's own files before its folders', each
// in the order of their names. Nothing whose name starts with a dot.
void walkFiles(const QString &folder, const std::function<void(const QString &path)> &each);

struct ScanFile {
    QString filename, path;
    qint64 size = 0;
};
struct ScanResult {
    QVector<ScanFile> raw, jpeg, video, gopro, other;
    qint64 totalSize = 0, goproSize = 0;
    int total() const { return raw.size() + jpeg.size() + video.size() + gopro.size() + other.size(); }
};
ScanResult scanFolder(const QString &path);     // (asks ffprobe about videos: a while)

// The day a file is from: when a JPEG says it was taken, else when the file was last written.
QString fileDate(const QString &path);
struct DateSample {
    QString filename, filepath;
    bool isRaw = false;
};
struct DateGroup {
    QString date;       // "2024-01-15"
    int total = 0, jpegs = 0, raws = 0;
    QVector<DateSample> samples;    // up to three, picked at random, JPEGs before RAWs
};
QVector<DateGroup> datePreviews(const QString &path);       // the pictures by day, newest first

QString detectedPrefix(const QString &projectPath);         // what an existing project's files are called before _0001
int nextFileNumber(const QString &folder, const QString &prefix);

struct ImportOptions {
    QString source, projectName, prefix, notes;
    QString preset = "dnxhd_1080p";
    bool convertGopro = true;
    bool deleteOriginals = false;       // move, not copy
    QStringList selectedDates;          // only pictures of these days (empty: all)
};
struct ImportResult {
    QString projectPath;
    int raw = 0, jpeg = 0, video = 0, other = 0;
    int converted = 0, toConvert = 0;
    int skippedByDate = 0;
    QStringList errors;         // "file: why"
    bool stopped = false;
    int copied() const { return raw + jpeg + video + other; }
};

class Importer : public QObject
{
    Q_OBJECT
public:
    Importer(const ImportOptions &options, const QString &library, QObject *parent = nullptr);
    void stop() { m_stop = true; }

public slots:
    void run();     // to its end: in a thread of its own

signals:
    void copying(int done, int total, const QString &file);
    void converting(double percent, int done, int total, const QString &file);
    void finished(const bb::ImportResult &result);

private:
    bool gopro(const QString &path);
    ImportOptions m_options;
    QString m_library;
    std::atomic_bool m_stop{false};
    QHash<QString, bool> m_gopro;       // (asked of ffprobe once)
};

}  // namespace bb

Q_DECLARE_METATYPE(bb::ImportResult)
