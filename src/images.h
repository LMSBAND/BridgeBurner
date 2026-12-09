// Pictures out of files: thumbnails for the grid, what the lightbox shows,
// darktable's renders of what was edited there, full-size JPEGs.
//
// A RAW file is shown by the JPEG its camera put inside it: every camera does,
// and it is found by looking for it (see rawPreview), so no RAW library is
// needed. One that was edited in darktable is shown as darktable renders it.
//
// A project keeps what was made in two folders of its own: .thumbnails and
// .previews. A cached picture's name has a stamp of the file's path and time
// in it (and its darktable sidecar's, if it was edited), so a changed file
// gets a new one.
#pragma once

#include <QImage>
#include <QString>

namespace bb {

QString sidecarPath(const QString &raw);            // photo.arw -> photo.arw.xmp
// Whether the sidecar has history beyond what darktable applies by itself on first opening a file.
bool hasDarktableEdits(const QString &raw);

// The largest JPEG inside a RAW file, upright, no larger than bound x bound
// (0: as it is). Null if the file has none that can be read.
QImage rawPreview(const QString &rawPath, int bound = 0);
// Any picture or RAW file, upright (as its EXIF says), within bound x bound.
QImage loadImage(const QString &path, int bound = 0);
// The day a JPEG says it was taken, "2024-01-15" ("": it does not say).
QString exifDate(const QString &jpegPath);

QString thumbnailDir(const QString &projectPath);   // (made if missing)
QString previewDir(const QString &projectPath);
QString thumbnailFile(const QString &file, const QString &projectPath);     // where its thumbnail is kept, made or not
// The file's thumbnail, made now if there is none. "": it cannot be made.
// These three take as long as the file takes: not for the window's thread.
QString thumbnail(const QString &file, const QString &projectPath);
// darktable's render of an edited RAW (its sidecar applied), kept in
// .previews. "": it was not edited there, there is no darktable, or it failed.
// always: render it even if it was not edited (for a RAW with no JPEG in it).
QString darktableRender(const QString &raw, const QString &projectPath, bool always = false);
// What the lightbox shows of a file.
QImage preview(const QString &file, const QString &projectPath, int bound = 0);

// A full-size JPEG of a file at `out`: a RAW through darktable (with its
// edits), a JPEG copied, anything else converted.
bool exportFullJpeg(const QString &src, const QString &out, QString *error);

bool saveJpeg(const QImage &image, const QString &path, int quality);   // whole or not at all

}  // namespace bb
