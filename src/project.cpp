#include "project.h"

#include "clean.h"
#include "images.h"

#include <cmath>
#include <QPainterPath>
#include <QDateTime>
#include <QRegularExpression>
#include <QPainter>

#include "apps.h"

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
    QFile f(projectPath + "/" + kMetadataFile);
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
    QSaveFile f(projectPath + "/" + kMetadataFile);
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
    for (const QString &name : QDir(m_path + "/" + kGimpDir).entryList(QDir::Files)) {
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

bool Project::editMetadata(const std::function<void(QJsonObject &)> &change)
{
    QJsonObject fresh = loadMetadata(m_path);       // (as it is on disk now: notes may have been saved since)
    change(fresh);
    if (!saveMetadata(m_path, fresh))
        return false;
    metadata = fresh;
    return true;
}

// A file is culled, kept, or neither: marking it one takes it off the other.
bool Project::cull(const QString &filename)
{
    return markAll({filename}, true);
}

bool Project::markAll(const QStringList &filenames, bool culled)
{
    const QSet<QString> these(filenames.begin(), filenames.end());
    const bool written = editMetadata([&](QJsonObject &fresh) {
        QSet<QString> culledNames = namesIn(fresh, "culled_files"), keptNames = namesIn(fresh, "kept_files");
        for (const QString &name : these) {
            (culled ? culledNames : keptNames).insert(name);
            (culled ? keptNames : culledNames).remove(name);
        }
        fresh["culled_files"] = sortedArray(culledNames);
        fresh["kept_files"] = sortedArray(keptNames);
    });
    if (!written)
        return false;
    for (FileInfo &f : files) {
        if (these.contains(f.filename)) {
            f.culled = culled;
            f.kept = !culled;
        }
    }
    return true;
}

bool Project::keep(const QString &filename)
{
    return markAll({filename}, false);
}

QHash<QString, Project::Mark> Project::marksOf(const QStringList &filenames) const
{
    const QJsonObject now = loadMetadata(m_path);
    const QSet<QString> culled = namesIn(now, "culled_files"), kept = namesIn(now, "kept_files");
    QHash<QString, Mark> out;
    for (const QString &name : filenames)
        out.insert(name, culled.contains(name) ? Mark::Culled : kept.contains(name) ? Mark::Kept : Mark::None);
    return out;
}

bool Project::setMarksOf(const QHash<QString, Mark> &marks)
{
    const bool written = editMetadata([&](QJsonObject &fresh) {
        QSet<QString> culled = namesIn(fresh, "culled_files"), kept = namesIn(fresh, "kept_files");
        for (auto it = marks.cbegin(); it != marks.cend(); ++it) {
            culled.remove(it.key());
            kept.remove(it.key());
            if (it.value() == Mark::Culled)
                culled.insert(it.key());
            else if (it.value() == Mark::Kept)
                kept.insert(it.key());
        }
        fresh["culled_files"] = sortedArray(culled);
        fresh["kept_files"] = sortedArray(kept);
    });
    if (!written)
        return false;
    for (FileInfo &f : files) {
        const auto it = marks.constFind(f.filename);
        if (it != marks.constEnd()) {
            f.culled = *it == Mark::Culled;
            f.kept = *it == Mark::Kept;
        }
    }
    return true;
}

bool Project::setLookAlikes(const QJsonObject &lookAlikes)
{
    return editMetadata([&](QJsonObject &fresh) { fresh["look_alikes"] = lookAlikes; });
}

bool Project::setNotes(const QString &notes)
{
    return editMetadata([&](QJsonObject &fresh) { fresh["notes"] = notes; });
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
    const QString base = m_path + "/" + kGimpDir + "/" + stemOf(filepath);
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
    const QString dir = m_path + "/" + kGimpDir, base = stemOf(raw);
    const QString out = dir + "/" + base + ".tif";      // (darktable writes .tif, not .tiff)
    QDir().mkpath(dir);
    if (QFileInfo::exists(out)) {
        if (!rebuild && QFileInfo(out).lastModified() >= QFileInfo(raw).lastModified())
            return out;
        if (!QFile::remove(out))
            return fail(QStringLiteral("Failed to delete old TIF"));
    }
    if (findDarktableCli().isEmpty())
        return fail(QStringLiteral("darktable not installed - needed for RAW files"));
    const Ran ran = darktableCli(raw, out, {"--hq", "true"}, 120000);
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

QString Project::quickJpgPath(const QString &filepath, bool another) const
{
    const QString stem = m_path + "/" + kExportsDir + "/" + stemOf(filepath);
    if (!another)
        return stem + ".jpg";
    for (int n = 2;; ++n) {
        const QString path = QStringLiteral("%1_v%2.jpg").arg(stem).arg(n);
        if (!QFile::exists(path))
            return path;
    }
}

QString Project::quickJpg(const QString &filepath, QString *error, const CleanedLight *held, const QString &as, const Glass *heldGlass) const
{
    const Glass glass = heldGlass ? *heldGlass : Glass();
    const QString out = as.isEmpty() ? quickJpgPath(filepath) : as, stem = out.left(out.size() - 4);
    const Look how = look(filepath);
    if (!isRawExt(extOf(filepath)) && how.isPlain() && glass.wide <= 0)
        return exportFullJpeg(filepath, out, error) ? out : QString();       // (nothing done to it here: as it is)

    CleanedLight read;
    const CleanedLight *light = held && !held->isNull() ? held : nullptr;
    if (!light) {
        read = keptLight(filepath, m_path, cleanBrightness());     // cleaned before, and kept
        if (!read.isNull())
            light = &read;
    }
    if (!light && (!how.isPlain() || glass.wide > 0 || findDarktableCli().isEmpty())) {
        read = plainLight(filepath, cleanBrightness());             // not cleaned: as it is, with its Look
        if (read.isNull()) {
            if (error)
                *error = read.error;
            return QString();
        }
        light = &read;
    }
    if (!light)
        return exportFullJpeg(filepath, out, error) ? out : QString();

    QImage picture = developed(light->srgb, light->frame, light->gain, how);
    if (glass.wide > 0 && glass.from > 0 && !picture.isNull()) {
        // The magnifying glass as it was held: a round piece of the picture, larger, where it was.
        const QImage whole = picture;
        const double cx = glass.x * whole.width(), cy = glass.y * whole.height(), out = glass.wide * whole.width();
        const QRectF where(cx - out, cy - out, 2 * out, 2 * out), what(cx - glass.from, cy - glass.from, 2 * glass.from, 2 * glass.from);
        QPainter p(&picture);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainterPath round;
        round.addEllipse(where);
        p.setClipPath(round);
        p.fillRect(where, Qt::black);
        p.drawImage(where, whole, what);
        p.setClipping(false);
        p.setPen(QPen(Qt::white, qMax(2.0, whole.width() / 700.0)));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(where);
    }
    bool ok = saveJpeg(picture, out, ExportQuality);
    if (ok && cleanSideBySide()) {
        // the original on the left, a thin gap, the picture as it now is on the right
        const QImage original = originalPicture(filepath, light->gain);
        if (!original.isNull()) {
            const int gap = qMax(4, picture.width() / 200);
            QImage both(original.width() + gap + picture.width(), qMax(original.height(), picture.height()), QImage::Format_RGB888);
            both.fill(Qt::black);
            QPainter p(&both);
            p.drawImage(0, 0, original);
            p.drawImage(original.width() + gap, 0, picture);
            p.end();
            ok = saveJpeg(both, stem + "_sidebyside.jpg", ExportQuality);
        }
    }
    if (!ok) {
        if (error)
            *error = QStringLiteral("The picture could not be written");
        return QString();
    }
    return out;
}

QString Project::originalOf(const QString &exportPath) const
{
    QString stem = stemOf(QFileInfo(exportPath).fileName());
    for (const char *made : {"_clean_sidebyside", "_sidebyside", "_clean"}) {
        if (stem.endsWith(QLatin1String(made), Qt::CaseInsensitive)) {
            stem.chop(int(qstrlen(made)));
            break;
        }
    }
    // (x_v2 is another export of x: unless the project has a file that is itself called x_v2)
    QStringList stems{stem};
    const QRegularExpressionMatch another = QRegularExpression(QStringLiteral("^(.+)_v\\d+$")).match(stem);
    if (another.hasMatch())
        stems << another.captured(1);
    for (const QString &each : stems) {
        QString found;
        for (const FileInfo &f : files) {
            if (f.isExport || stemOf(f.filename).compare(each, Qt::CaseInsensitive) != 0)
                continue;
            if (f.type == FileType::Raw)
                return f.filepath;
            if (found.isEmpty())
                found = f.filepath;
        }
        if (!found.isEmpty())
            return found;
    }
    return QString();
}

Look Project::look(const QString &filepath) const
{
    return Look::fromJson(loadMetadata(m_path).value("looks").toObject().value(QFileInfo(filepath).fileName()).toObject());
}

QVector<QPair<QString, Look>> Project::recentLooks() const
{
    const QJsonObject all = loadMetadata(m_path), looks = all.value("looks").toObject(), times = all.value("look_times").toObject();
    QVector<QPair<QString, QString>> order;     // when, and whose
    for (auto it = looks.begin(); it != looks.end(); ++it)
        order.append({times.value(it.key()).toString(), it.key()});
    std::sort(order.begin(), order.end(), [](const QPair<QString, QString> &a, const QPair<QString, QString> &b) { return a.first > b.first; });
    QVector<QPair<QString, Look>> out;
    for (const auto &each : order)
        out.append({each.second, Look::fromJson(looks.value(each.second).toObject())});
    return out;
}

bool Project::noteLooked(const QString &filename, double seconds) const
{
    QJsonObject fresh = loadMetadata(m_path);       // (as it is on disk now)
    QJsonObject all = fresh.value("looked").toObject();
    QJsonObject one = all.value(filename).toObject();
    one["at"] = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
    one["seconds"] = std::round((one.value("seconds").toDouble() + seconds) * 10) / 10;
    all[filename] = one;
    fresh["looked"] = all;
    return saveMetadata(m_path, fresh);
}

QHash<QString, Project::Looked> Project::looked() const
{
    QHash<QString, Looked> out;
    const QJsonObject all = loadMetadata(m_path).value("looked").toObject();
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QJsonObject one = it.value().toObject();
        out.insert(it.key(), Looked{one.value("at").toString(), one.value("seconds").toDouble()});
    }
    return out;
}

bool Project::setLook(const QString &filepath, const Look &look) const
{
    QJsonObject fresh = loadMetadata(m_path);       // (as it is on disk now)
    QJsonObject looks = fresh.value("looks").toObject();
    const QString name = QFileInfo(filepath).fileName();
    // (when each was last changed is kept beside them: the lightbox steps back through the latest)
    QJsonObject times = fresh.value("look_times").toObject();
    if (look.isPlain()) {
        looks.remove(name);
        times.remove(name);
    } else {
        if (looks.value(name).toObject() != look.toJson())
            times[name] = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
        looks[name] = look.toJson();
    }
    if (times.isEmpty())
        fresh.remove("look_times");
    else
        fresh["look_times"] = times;
    if (looks.isEmpty())
        fresh.remove("looks");
    else
        fresh["looks"] = looks;
    return saveMetadata(m_path, fresh);
}

}  // namespace bb
