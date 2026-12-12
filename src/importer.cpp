#include "importer.h"

#include "config.h"
#include "convert.h"
#include "images.h"
#include "project.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRandomGenerator>
#include <QSet>

#include <algorithm>

namespace bb {

void walkFiles(const QString &folder, const std::function<void(const QString &)> &each)
{
    const QDir dir(folder);
    for (const QString &name : dir.entryList(QDir::Files | QDir::Hidden, QDir::Name)) {
        if (!name.startsWith('.'))
            each(dir.filePath(name));
    }
    for (const QString &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name)) {
        if (!name.startsWith('.'))
            walkFiles(dir.filePath(name), each);
    }
}

ScanResult scanFolder(const QString &path)
{
    ScanResult result;
    walkFiles(path, [&](const QString &file) {
        const QFileInfo fi(file);
        const ScanFile entry{fi.fileName(), file, fi.size()};
        result.totalSize += entry.size;
        const QString ext = extOf(entry.filename);
        if (isRawExt(ext))
            result.raw.append(entry);
        else if (isImageExt(ext))
            result.jpeg.append(entry);
        else if (isVideoExt(ext)) {
            if (isGopro(file)) {
                result.gopro.append(entry);
                result.goproSize += entry.size;
            } else {
                result.video.append(entry);
            }
        } else {
            result.other.append(entry);
        }
    });
    return result;
}

QString fileDate(const QString &path)
{
    if (isImageExt(extOf(path))) {
        const QString taken = exifDate(path);
        if (!taken.isEmpty())
            return taken;
    }
    const QFileInfo fi(path);
    return fi.exists() ? fi.lastModified().toString("yyyy-MM-dd") : QString();
}

QVector<DateGroup> datePreviews(const QString &path)
{
    QMap<QString, QVector<DateSample>> byDate;
    walkFiles(path, [&](const QString &file) {
        const QString ext = extOf(file);
        if (!isImageExt(ext) && !isRawExt(ext))
            return;
        const QString date = fileDate(file);
        if (!date.isEmpty())
            byDate[date].append({QFileInfo(file).fileName(), file, isRawExt(ext)});
    });
    QVector<DateGroup> groups;
    for (auto it = byDate.constEnd(); it != byDate.constBegin();) {
        --it;
        DateGroup g;
        g.date = it.key();
        g.total = it.value().size();
        QVector<DateSample> jpegs, raws;
        for (const DateSample &s : it.value())
            (s.isRaw ? raws : jpegs).append(s);
        g.jpegs = jpegs.size();
        g.raws = raws.size();
        // JPEGs first: they are quicker to show. RAWs fill what is left of the three.
        for (QVector<DateSample> *from : {&jpegs, &raws}) {
            while (g.samples.size() < 3 && !from->isEmpty())
                g.samples.append(from->takeAt(QRandomGenerator::global()->bounded(from->size())));
        }
        groups.append(g);
    }
    return groups;
}

// "vacation_0012" -> ("vacation", 12); false if the name does not end in _digits.
static bool numbered(const QString &stem, QString *prefix, int *number)
{
    const int at = stem.lastIndexOf('_');
    if (at <= 0 || at == stem.size() - 1)
        return false;
    bool ok = false;
    const QString digits = stem.mid(at + 1);
    for (const QChar ch : digits) {
        if (!ch.isDigit())
            return false;
    }
    *number = digits.toInt(&ok);
    *prefix = stem.left(at);
    return ok;
}

QString detectedPrefix(const QString &projectPath)
{
    for (const QString &subdir : kSubdirs) {
        const QStringList files = QDir(projectPath + "/" + subdir).entryList(QDir::Files, QDir::Name);
        for (const QString &name : files) {
            if (name.startsWith('.'))
                continue;
            QString prefix;
            int number = 0;
            if (numbered(stemOf(name), &prefix, &number))
                return prefix;
            break;      // (the folder's first file says)
        }
    }
    return QString();
}

int nextFileNumber(const QString &folder, const QString &prefix)
{
    if (prefix.isEmpty())
        return 1;
    int most = 0;
    for (const QString &name : QDir(folder).entryList(QDir::Files)) {
        QString has;
        int number = 0;
        if (!name.startsWith('.') && numbered(stemOf(name), &has, &number) && has == prefix)
            most = qMax(most, number);
    }
    return most + 1;
}

// A copy that is the original in everything, when it was written included
// (the day a RAW is from is read off that).
static bool copyFile(const QString &from, const QString &to, bool move, QString *why)
{
    const QDateTime written = QFileInfo(from).lastModified();
    QFile src(from);
    const bool ok = move ? src.rename(to) : src.copy(to);
    if (!ok) {
        *why = src.errorString();
        return false;
    }
    QFile dst(to);
    if (dst.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
        dst.setFileTime(written, QFileDevice::FileModificationTime);
    return true;
}

Importer::Importer(const ImportOptions &options, const QString &library, QObject *parent)
    : QObject(parent), m_options(options), m_library(library)
{
    qRegisterMetaType<bb::ImportResult>();
}

bool Importer::gopro(const QString &path)
{
    auto it = m_gopro.constFind(path);
    if (it == m_gopro.constEnd())
        it = m_gopro.insert(path, isGopro(path));
    return it.value();
}

// The path, or (it is taken) the same with _1, _2... before its extension: nothing is written over.
static QString freeName(const QString &path)
{
    const QFileInfo info(path);
    const QString dir = info.absolutePath(), base = stemOf(info.fileName()), ext = extOf(info.fileName());
    QString free = path;
    for (int again = 1; QFileInfo::exists(free); ++again)
        free = dir + "/" + QStringLiteral("%1_%2%3").arg(base).arg(again).arg(ext);
    return free;
}

void Importer::run()
{
    ImportResult result;
    const ImportOptions &o = m_options;
    const QString project = m_library + "/" + o.projectName;
    result.projectPath = project;
    Project::create(project);
    const QSet<QString> dates(o.selectedDates.begin(), o.selectedDates.end());

    // What there is to do: each file, and the folder it goes to ("": a GoPro video, converted afterwards).
    struct Todo {
        QString path, subdir;
    };
    QVector<Todo> todo;
    QStringList toConvert;
    walkFiles(o.source, [&](const QString &file) {
        const QString ext = extOf(file);
        if (stemOf(file).toLower().contains("_dnxhd"))
            return;     // one that was converted already
        const bool picture = isImageExt(ext) || isRawExt(ext);
        if (picture && !dates.isEmpty()) {
            const QString date = fileDate(file);
            if (!date.isEmpty() && !dates.contains(date)) {
                ++result.skippedByDate;
                return;
            }
        }
        if (isVideoExt(ext) && o.convertGopro && gopro(file)) {
            toConvert << file;
            return;
        }
        todo.append({file, isRawExt(ext) ? "RAW" : isImageExt(ext) ? "JPEG" : isVideoExt(ext) ? "Video" : "Other"});
    });
    result.toConvert = toConvert.size();

    QHash<QString, int> counters;
    for (const QString &subdir : kSubdirs)
        counters[subdir] = nextFileNumber(project + "/" + subdir, o.prefix);

    // The project's notes: a new project's are these; an existing one's get these added under a date.
    const bool had = QFileInfo::exists(project + "/" + kMetadataFile);
    QJsonObject metadata = loadMetadata(project);
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    metadata["last_import"] = now;
    if (!had) {
        metadata["notes"] = o.notes;
        metadata["import_source"] = o.source;
    } else if (!o.notes.isEmpty()) {
        const QString existing = metadata.value("notes").toString();
        metadata["notes"] = existing.isEmpty() || existing == o.notes
                                ? o.notes
                                : existing + "\n\n--- " + QDate::currentDate().toString("yyyy-MM-dd") + " ---\n" + o.notes;
    }

    int done = 0;
    emit copying(0, todo.size(), QString());
    for (const Todo &t : todo) {
        if (m_stop) {
            result.stopped = true;
            break;
        }
        const QString filename = QFileInfo(t.path).fileName(), ext = extOf(filename);
        const QString name = o.prefix.isEmpty() ? filename : QStringLiteral("%1_%2%3").arg(o.prefix).arg(counters[t.subdir], 4, 10, QLatin1Char('0')).arg(ext);
        const QString dest = freeName(project + "/" + t.subdir + "/" + name);
        QString why;
        if (copyFile(t.path, dest, o.deleteOriginals, &why)) {
            ++counters[t.subdir];
            ++(t.subdir == "RAW" ? result.raw : t.subdir == "JPEG" ? result.jpeg : t.subdir == "Video" ? result.video : result.other);
            if (t.subdir == "RAW" || t.subdir == "JPEG")
                thumbnail(dest, project);       // made now, so the grid has them when it opens
        } else {
            result.errors << filename + ": " + why;
        }
        emit copying(++done, todo.size(), filename);
    }
    saveMetadata(project, metadata);

    if (!result.stopped && !toConvert.isEmpty()) {
        const Preset &preset = presetOf(o.preset);
        int counter = counters["Video"];
        for (int i = 0; i < toConvert.size(); ++i) {
            if (m_stop) {
                result.stopped = true;
                break;
            }
            const QString input = toConvert[i], filename = QFileInfo(input).fileName();
            const QString out = freeName(project + "/Video/"
                                         + (o.prefix.isEmpty() ? stemOf(filename) : QStringLiteral("%1_%2").arg(o.prefix).arg(counter, 4, 10, QLatin1Char('0')))
                                         + preset.extension);
            emit converting(100.0 * i / toConvert.size(), result.converted, toConvert.size(), filename);
            const Converted c = convertVideo(input, out, preset, [&](double percent) {
                emit converting((i + percent / 100) / toConvert.size() * 100, result.converted, toConvert.size(), filename);
            }, &m_stop);
            if (c.ok) {
                ++result.converted;
                ++counter;
                if (o.deleteOriginals)
                    QFile::remove(input);
            } else if (c.error == "Stopped") {
                result.stopped = true;
                break;
            } else {
                result.errors << filename + ": " + c.error;
            }
        }
        emit converting(100, result.converted, toConvert.size(), QString());
    }
    emit finished(result);
}

}  // namespace bb
