// What the sensor counted: a RAW file's own numbers, before anything is made
// of them. Read by LibRaw (third_party/libraw).
//
// The pictures Bridge Burner shows of a RAW file still come from the JPEG its
// camera put inside it (images.h). This is for work that needs the readings
// themselves.
#pragma once

#include "grid.h"

#include <QImage>
#include <QString>
#include <QVector>

#include <memory>

namespace bb {

// A Bayer sensor's frame: one reading a photosite, each behind a red, a green
// or a blue filter, in a pattern that repeats every two rows and two columns.
struct RawFrame {
    int width = 0, height = 0;          // of the part that is picture
    QVector<quint16> mosaic;            // width * height readings, row after row, as the file has them
    int colour[2][2] = {};              // the filter over each photosite of the 2x2: 0 red, 1 green, 2 blue
    float black[2][2] = {};             // what each of them reads in the dark
    float white = 0;                    // what a photosite reads when it is full
    float whiteBalance[3] = {};         // what the camera multiplied red, green and blue by, green being 1
    float camXyz[3][3] = {};            // XYZ to the camera's red, green and blue, in daylight (D65) where the file gives a choice
    float iso = 0;
    int turn = 0;                       // degrees clockwise to turn it upright: 0, 90, 180, 270
    QString make, model;

    bool isNull() const { return mosaic.isEmpty(); }
    quint16 at(int row, int column) const { return mosaic[row * width + column]; }
};

// The file's frame. Null if it cannot be read, or is not a Bayer sensor's
// (error then says which). As long as the file takes: not for the window's thread.
RawFrame readRaw(const QString &path, QString *error = nullptr);

// What a RAW file says of how it was taken (images.h), from what the file says of
// itself: the picture is not read, so it is quick.
struct PhotoFacts;
PhotoFacts rawFacts(const QString &path);

// The ISO a RAW file says it was taken at, from what the file says of itself:
// the picture is not read, so it is quick. 0: it does not say, or cannot be read.
float rawIso(const QString &path);

// A RAW file held open, for LibRaw to develop: its own readings, or others put in their place.
class RawFile
{
public:
    explicit RawFile(const QString &path);
    ~RawFile();
    bool isOpen() const;
    QString error() const;              // why it is not, or why the last thing asked failed
    const RawFrame &frame() const;

    // LibRaw's demosaic of a mosaic (black taken off, as mosaicOf() gives it; null: the
    // file's own): red, green and blue, linear, white balanced, the camera's own colours,
    // 0 to 1, as the sensor has it (not turned upright). Each the frame's size; or, if
    // half, half of it each way, every 2x2 of photosites made one place: much the quicker.
    bool linear(const Grid *mosaic, Grid rgb[3], bool half = false);
    // LibRaw's own finished picture of a mosaic: sRGB, brightened as LibRaw does, upright.
    QImage picture(const Grid *mosaic = nullptr);

private:
    struct Private;
    std::unique_ptr<Private> d;
};

}  // namespace bb
