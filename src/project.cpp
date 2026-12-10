#include "project.h"

#include "clean.h"
#include "images.h"

#include <QPainter>

#include "apps.h"
#include "images.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace bb {

namespace {

QSet<QString> namesIn(const QJsonObject &metadata, const char *key)
{
    QSet<QString> out;
    for (const QJsonValue &v : metadata.value(QLatin1String(key)).toArray())
        out.insert(v.toString());
    return out;
}

QJsonArray sortedArray(const QSet<QString> &names)
{
    QStringList list = names.values();
    list.sort();
    return QJsonArray::fromStringList(list);
}

FileInfo infoOf(const QString &filepath)
{
    const QFileInfo fi(filepath);
    FileInfo info;
    info.filename = fi.fileName();
    info.filepath = filepath;
    info.type = fileType(info.filename);
    info.size = fi.size();
    info.modified = fi.lastModified();
    const QString parent = fi.dir().dirName();
    info.subdir = kSubdirs.contains(parent) ? parent : QStringLiteral("Other");
    info.canThumbnail = info.type == FileType::Image || info.type == FileType::Raw;
    return info;
}

bool lessByName(const QString &a, const QString &b)
{
    const int c = a.compare(b, Qt::CaseInsensitive);
    return c != 0 ? c < 0 : a < b;
}

QString when(const QString &path)
{
    return QFileInfo(path).lastModified().toString("yyyy-MM-dd HH:mm");
}

}  // namespace

QJsonObject loadMetadata(const QString &projectPath)
{
    QFile f(projectPath + "/.metadata.json");
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject())
            return doc.object();
    }
    return QJsonObject{{"notes", ""},
                       {"created", QDateTime::currentDateTime().toString(Qt::ISODateWithMs)},
                       {"project_name", QDir(projectPath).dirName()},
                       {"culled_files", QJsonArray()},
                       {"session_notes", QJsonArray()}};
}

bool saveMetadata(const QString &projectPath, const QJsonObject &metadata)
{
    QSaveFile f(projectPath + "/.metadata.json");
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(metadata).toJson(QJsonDocument::Indented));
    return f.commit();
}

bool Project::isValid(const QString &path)
{
    if (!QFileInfo(path).isDir())
        return false;
    for (const QString &subdir : kSubdirs) {
        if (QFileInfo::exists(path + "/" + subdir))
            return true;
    }
    return false;
}

QStringList Project::mediaFiles(const QString &projectPath)
{
    QStringList files;
    for (const QString &subdir : kSubdirs) {
        const QDir dir(projectPath + "/" + subdir);
        for (const QString &name : dir.entryList(QDir::Files | QDir::Hidden)) {
            if (name.startsWith('.'))
                continue;       // hidden files, metadata
            const QString ext = extOf(name);
            if (isImageExt(ext) || isRawExt(ext) || isVideoExt(ext))
                files << dir.filePath(name);
        }
    }
    return files;
}

QVector<ProjectSummary> Project::list(const QString &library)
{
    QVector<ProjectSummary> out;
    for (const QString &name : QDir(library).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString path = library + "/" + name;
        if (!isValid(path))
            continue;
        const QJsonObject metadata = loadMetadata(path);
        ProjectSummary p;
        p.name = name;
        p.path = path;
        p.totalFiles = mediaFiles(path).size();
        p.culledCount = metadata.value("culled_files").toArray().size();
        p.created = metadata.value("created").toString();
        p.notes = metadata.value("notes").toString();
        out.append(p);
    }
    std::sort(out.begin(), out.end(), [](const ProjectSummary &a, const ProjectSummary &b) { return lessByName(a.name, b.name); });
    return out;
}

bool Project::create(const QString &path)
{
    bool ok = true;
    for (const QString &subdir : kSubdirs)
        ok = QDir().mkpath(path + "/" + subdir) && ok;
    return ok;
}

bool Project::remove(const QString &path, QString *error)
{
    if (!isValid(path)) {
        if (error)
            *error = QStringLiteral("Project not found");
        return false;
    }
    if (!QDir(path).removeRecursively()) {
        if (error)
            *error = QStringLiteral("Some of its files could not be deleted");
        return false;
    }
    return true;
}

QString Project::name() const
{
    return QDir(m_path).dirName();
}

bool Project::load()
{
    files.clear();
    exports.clear();
    if (!isValid(m_path))
        return false;
    metadata = loadMetadata(m_path);
    const QSet<QString> culled = namesIn(metadata, "culled_files"), kept = namesIn(metadata, "kept_files");

    // What GIMP has of each file: its own project (.xcf) and the TIFF made for it.
    QSet<QString> xcf, tif;
    for (const QString &name : QDir(m_path + "/.gimp_temp").entryList(QDir::Files)) {
        const QString base = stemOf(name).toLower(), ext = extOf(name);
        if (ext == ".xcf")
            xcf.insert(base);
        else if (ext == ".tif" || ext == ".tiff")
            tif.insert(base);
    }

    for (const QString &path : mediaFiles(m_path)) {
        FileInfo info = infoOf(path);
        info.culled = culled.contains(info.filename);
        info.kept = kept.contains(info.filename);
        const QString base = stemOf(info.filename).toLower();
        info.hasXcf = xcf.contains(base);
        info.hasTif = tif.contains(base);
        info.hasDarktable = hasDarktableEdits(path);
        files.append(info);
    }
    std::sort(files.begin(), files.end(), [](const FileInfo &a, const FileInfo &b) { return lessByName(a.filename, b.filename); });

    const QDir exportsDir(m_path + "/" + kExportsDir);
    for (const QString &name : exportsDir.entryList(QDir::Files)) {
        const QString ext = extOf(name);
        if (name.startsWith('.') || (ext != ".jpg" && ext != ".jpeg"))
            continue;
        FileInfo info = infoOf(exportsDir.filePath(name));
        info.displayName = name;
        info.filename = QString::fromLatin1(kExportsDir) + "/" + name;
        info.isExport = true;
        exports.append(info);
    }
    std::sort(exports.begin(), exports.end(), [](const FileInfo &a, const FileInfo &b) { return a.modified > b.modified; });
    return true;
}

int Project::culledCount() const
{
    return int(std::count_if(files.begin(), files.end(), [](const FileInfo &f) { return f.culled; }));
}

int Project::keptCount() const
{
    return int(std::count_if(files.begin(), files.end(), [](const FileInfo &f) { return f.kept; }));
}

// A file is culled, kept, or neither: marking it one takes it off the other.
static bool mark(Project *p, const QString &filename, bool culled)
{
    QJsonObject metadata = loadMetadata(p->path());     // (as it is on disk now: notes may have been saved since)
    QSet<QString> culledNames = namesIn(metadata, "culled_files"), keptNames = namesIn(metadata, "kept_files");
    (culled ? culledNames : keptNames).insert(filename);
    (culled ? keptNames : culledNames).remove(filename);
    metadata["culled_files"] = sortedArray(culledNames);
    metadata["kept_files"] = sortedArray(keptNames);
    if (!saveMetadata(p->path(), metadata))
        return false;
    p->metadata = metadata;
    for (FileInfo &f : p->files) {
        if (f.filename == filename) {
            f.culled = culled;
            f.kept = !culled;
        }
    }
    return true;
}

bool Project::cull(const QString &filename)
{
    return mark(this, filename, true);
}

bool Project::keep(const QString &filename)
{
    return mark(this, filename, false);
}

bool Project::setNotes(const QString &notes)
{
    QJsonObject fresh = loadMetadata(m_path);
    fresh["notes"] = notes;
    if (!saveMetadata(m_path, fresh))
        return false;
    metadata = fresh;
    return true;
}

Project::Deleted Project::deleteCulled()
{
    Deleted result;
    QJsonObject fresh = loadMetadata(m_path);
    for (const QJsonValue &v : fresh.value("culled_files").toArray()) {
        const QString filename = v.toString();
        bool failed = false;
        for (const QString &subdir : kSubdirs) {
            QFile f(m_path + "/" + subdir + "/" + filename);
            if (!f.exists())
                continue;
            if (!f.remove()) {
                result.errors << filename + ": " + f.errorString();
                failed = true;
            } else {
                QFile::remove(keptCleaningPath(f.fileName(), m_path));     // its cleaning goes with it
            }
            break;
        }
        if (!failed)
            result.deleted << filename;     // (one that was gone already counts: it is off the list either way)
    }
    fresh["culled_files"] = QJsonArray();
    saveMetadata(m_path, fresh);
    load();
    return result;
}

QVector<Project::GimpChoice> Project::gimpChoices(const QString &filepath) const
{
    QVector<GimpChoice> choices;
    if (!isRawExt(extOf(filepath)))
        return choices;
    const QString base = m_path + "/.gimp_temp/" + stemOf(filepath);
    const QString xcf = base + ".xcf", tif = base + ".tif";
    const bool hasXcf = QFileInfo::exists(xcf), hasTif = QFileInfo::exists(tif);
    if (hasXcf)
        choices.append({"xcf", xcf, QStringLiteral("GIMP Project (.xcf) - %1").arg(when(xcf))});
    if (hasTif)
        choices.append({"tif", tif, hasXcf ? QStringLiteral("TIFF (.tif) - %1").arg(when(tif)) : QStringLiteral("Open existing TIFF - %1").arg(when(tif))});
    if (hasXcf || hasTif)
        choices.append({"rebuild", filepath, hasXcf ? QStringLiteral("Rebuild TIFF from RAW") : QStringLiteral("Rebuild TIFF from RAW (if corrupted)")});
    else
        choices.append({"convert", filepath, QStringLiteral("Convert RAW to TIFF and open in GIMP")});
    return choices;
}

QString Project::tiffForGimp(const QString &raw, bool rebuild, QString *error) const
{
    auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        return QString();
    };
    const QString dir = m_path + "/.gimp_temp", base = stemOf(raw);
    const QString out = dir + "/" + base + ".tif";      // (darktable writes .tif, not .tiff)
    QDir().mkpath(dir);
    if (QFileInfo::exists(out)) {
        if (!rebuild && QFileInfo(out).lastModified() >= QFileInfo(raw).lastModified())
            return out;
        if (!QFile::remove(out))
            return fail(QStringLiteral("Failed to delete old TIF"));
    }
    const QStringList cli = findDarktableCli();
    if (cli.isEmpty())
        return fail(QStringLiteral("darktable not installed - needed for RAW files"));
    // Without its own presets darktable-cli leaves darktable's database alone: it then runs beside an open
    // darktable, and cannot be stopped by (or leave behind) that database's lock.
    QStringList cmd = cli;
    cmd << raw << out << "--hq" << "true" << "--apply-custom-presets" << "false";
    const Ran ran = runProgram(cmd, 120000);
    if (!ran.ok)
        return fail(QStringLiteral("darktable-cli failed: %1").arg(ran.err.left(200)));
    if (QFileInfo::exists(out))
        return out;
    for (const QString &name : QDir(dir).entryList(QDir::Files)) {      // whatever darktable called it
        if (name.contains(base))
            return dir + "/" + name;
    }
    return fail(QStringLiteral("Conversion failed - no output file created"));
}

QString Project::quickJpg(const QString &filepath, QString *error) const
{
    const QString out = m_path + "/" + kExportsDir + "/" + stemOf(filepath) + ".jpg";
    return exportFullJpeg(filepath, out, error) ? out : QString();
}

QString Project::cleanJpg(const QString &filepath, QString *error, const std::function<void(int)> &said, const CleanedLight *held) const
{
    Cleaned cleaned;
    if (held && !held->isNull()) {
        cleaned.picture = developed(held->srgb, held->frame, held->gain, look(filepath));
        if (cleanSideBySide())
            cleaned.original = originalPicture(filepath, held->gain);
    } else {
        // cleaned before, and kept: read back. If not, cleaned now, and kept.
        CleanedLight light = keptLight(filepath, m_path, cleanBrightness());
        if (light.isNull())
            light = cleanLight(filepath, cleanBrightness(), said, nullptr, m_path);
        cleaned.error = light.error;
        if (!light.isNull()) {
            cleaned.picture = developed(light.srgb, light.frame, light.gain, look(filepath));
            if (cleanSideBySide())
                cleaned.original = originalPicture(filepath, light.gain);
        }
    }
    if (cleaned.picture.isNull()) {
        if (error)
            *error = cleaned.error;
        return QString();
    }
    const QString stem = m_path + "/" + kExportsDir + "/" + stemOf(filepath);
    const QString out = stem + "_clean.jpg";
    bool ok = saveJpeg(cleaned.picture, out, 95);
    if (ok && !cleaned.original.isNull()) {
        // the original on the left, a thin gap, the cleaned one on the right
        const int gap = qMax(4, cleaned.picture.width() / 200);
        QImage both(cleaned.original.width() + gap + cleaned.picture.width(), qMax(cleaned.original.height(), cleaned.picture.height()), QImage::Format_RGB888);
        both.fill(Qt::black);
        QPainter p(&both);
        p.drawImage(0, 0, cleaned.original);
        p.drawImage(cleaned.original.width() + gap, 0, cleaned.picture);
        p.end();
        ok = saveJpeg(both, stem + "_clean_sidebyside.jpg", 95);
    }
    if (!ok) {
        if (error)
            *error = QStringLiteral("The cleaned picture could not be written");
        return QString();
    }
    return out;
}

QString Project::originalOf(const QString &exportPath) const
{
    QString stem = stemOf(QFileInfo(exportPath).fileName());
    for (const char *made : {"_clean_sidebyside", "_clean"}) {
        if (stem.endsWith(QLatin1String(made), Qt::CaseInsensitive)) {
            stem.chop(int(qstrlen(made)));
            break;
        }
    }
    QString found;
    for (const FileInfo &f : files) {
        if (f.isExport || stemOf(QFileInfo(f.filepath).fileName()).compare(stem, Qt::CaseInsensitive) != 0)
            continue;
        if (f.type == FileType::Raw)
            return f.filepath;
        if (found.isEmpty())
            found = f.filepath;
    }
    return found;
}

Look Project::look(const QString &filepath) const
{
    return Look::fromJson(loadMetadata(m_path).value("looks").toObject().value(QFileInfo(filepath).fileName()).toObject());
}

bool Project::setLook(const QString &filepath, const Look &look) const
{
    QJsonObject fresh = loadMetadata(m_path);       // (as it is on disk now)
    QJsonObject looks = fresh.value("looks").toObject();
    const QString name = QFileInfo(filepath).fileName();
    if (look.isPlain())
        looks.remove(name);
    else
        looks[name] = look.toJson();
    if (looks.isEmpty())
        fresh.remove("looks");
    else
        fresh["looks"] = looks;
    return saveMetadata(m_path, fresh);
}

}  // namespace bb
