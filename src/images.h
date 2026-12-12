// Pictures out of files: thumbnails for the grid, what the lightbox shows,
// darktable's renders of what was edited there, full-size JPEGs.
//
// A RAW file is shown by the JPEG its camera put inside it: every camera does,
// and it is found by looking for it (see rawPreview), which is quicker than
// developing it. One that was edited in darktable is shown as darktable renders it.
//
// A project keeps what was made in two folders of its own: .thumbnails and
// .previews. A cached picture's name has a stamp of the file's path and time
// in it (and its darktable sidecar's, if it was edited), so a changed file
// gets a new one.
//
// What the lightbox shows is kept too, at the size it was shown at: a photo
// that was come to once (or was got ready, see Loader::prepareView) is a small
// JPEG to read the next time, not a camera's whole one to scale down. A video
// is shown by one still of it, which ffmpeg takes: the video itself is not
// opened until it is played.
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

// What a photo says of how it was taken. What it does not say is 0, or "".
struct PhotoFacts {
    QString camera, lens;       // "Canon EOS 6D Mark II", "EF100-400mm f/4.5-5.6L IS II USM"
    QString taken;              // "2024-01-15 14:22"
    double iso = 0;
    double shutter = 0;         // seconds
    double aperture = 0;        // the f-number
    double focal = 0;           // millimetres
    int width = 0, height = 0;  // upright
};
PhotoFacts jpegFacts(const QString &jpegPath);
PhotoFacts photoFacts(const QString &path);         // ...of any photo: a RAW file's or a JPEG's, as it is
QString cameraName(const QString &make, const QString &model);     // "Canon" "Canon EOS R5" -> "Canon EOS R5"; "SONY" "ILCE-9" -> "SONY ILCE-9"      // a JPEG's, from its EXIF (a RAW file's: rawFacts(), raw.h)
// One line of them, and how large the file is: "ISO 3200 · 1/2000 s · f/2.8 · 85 mm · SONY ILCE-9 · 3936 × 2624 · 24.1 MB · 2024-01-15 14:22"
QString factsLine(const PhotoFacts &facts, qint64 fileSize);

QString thumbnailDir(const QString &projectPath);   // (made if missing)
QString previewDir(const QString &projectPath);
QString thumbnailFile(const QString &file, const QString &projectPath);     // where its thumbnail is kept, made or not
// The file's thumbnail, made now if there is none. "": it cannot be made.
// These three take as long as the file takes: not for the window's thread.
QString thumbnail(const QString &file, const QString &projectPath);
// darktable's render of an edited RAW (its sidecar applied), kept in
// .previews. "": it was not edited there, there is no darktable, or it failed.
// always: render it even if it was not edited (for a RAW with no JPEG in it).
// darktable-cli on a RAW file (with its darktable edits, if it has them) to `out`, with what else is
// given: one at a time. Not there: not ok, and said so.
struct Ran;
Ran darktableCli(const QString &raw, const QString &out, const QStringList &also, int timeoutMs);
QString darktableRender(const QString &raw, const QString &projectPath, bool always = false);
// What the lightbox shows of a file: read from where the project keeps it, if it
// is kept there; made (and, with a bound, kept) if not.
QImage preview(const QString &file, const QString &projectPath, int bound = 0);
QString previewFile(const QString &file, const QString &projectPath, int bound);   // where it is kept, made or not
// A still of a video, within bound x bound: null without ffmpeg, or if it has no picture.
QImage videoStill(const QString &videoPath, int bound);
enum { VideoStillSize = 1280 };     // how large the still a project keeps of a video is

// A full-size JPEG of a file at `out`: a RAW through darktable (with its
// edits), a JPEG copied, anything else converted.
bool exportFullJpeg(const QString &src, const QString &out, QString *error);

bool saveJpeg(const QImage &image, const QString &path, int quality);   // whole or not at all

}  // namespace bb
