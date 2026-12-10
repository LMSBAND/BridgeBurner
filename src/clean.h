// Noise taken off a RAW file, and its blur undone: by what the sensor is, not
// by anything learned from other pictures.
//
// A Bayer sensor is four sensors laid through each other: red, two greens,
// blue. Each photosite counts photons (which come unevenly: the fewer, the
// more so) and is read through an amplifier (which adds a little of its own).
// In the file's own numbers, black taken off:
//
//     variance of a reading = a * the reading + b
//
// a and b are measured from the file: the two greens are two readings of
// nearly the same light, so where the picture is flat their difference is
// noise and nothing else. With them every reading can be restated so that it
// is off by 1, whatever its brightness ("stabilised").
//
// Then the cleaning is recognition: has this patch been seen before, elsewhere
// in this picture? For a place and a candidate near it, each of the four
// colours compares its own small patch at the two. If they are the same
// surface, the squared differences add up to a known amount, give or take a
// known amount; the four pool what they found, and a candidate within that
// stands in. Each place becomes the mean of all that stood in for it. Four
// colours judging together know a likeness from a coincidence of noise far
// better than one does: the readings averaged are mostly not the ones that
// chose what to average.
//
// The sharpening is in sharpen.h. Both were worked out and measured in Python
// first (MontySAI/experiments/denoise): this follows that, stage for stage.
#pragma once

#include "grid.h"
#include "light.h"
#include "raw.h"

#include <QImage>

#include <atomic>
#include <functional>

namespace bb {

struct NoiseModel {
    double a = 0, b = 0;        // variance = a * reading + b
    bool isNull() const { return a <= 0; }
};

// The frame's four colours apart: red, the first green, the second green, blue. Each half the frame's size.
struct Planes {
    Grid p[4];
};

Grid mosaicOf(const RawFrame &frame);                               // the readings as numbers, black taken off
Planes planesOf(const Grid &mosaic, const RawFrame &frame);
void weave(const Planes &planes, const RawFrame &frame, Grid &mosaic);     // the planes put back into the mosaic
float whiteOf(const RawFrame &frame);                               // a full photosite, black taken off

// a and b, from the two greens. Null if the frame is too small or too busy to tell.
NoiseModel measureNoise(const Planes &planes, float white);
Planes stabilised(const Planes &planes, const NoiseModel &noise);
Planes unstabilised(const Planes &planes, const NoiseModel &noise);
// The cleaning, of stabilised planes (the frame says how they lie in the mosaic).
// Stand-ins are found three ways, each where the one before cannot:
//   the squares   as above: a little square the same as this one, somewhere near
//   turned        where the squares found few: the same square lying another way,
//                 turned or mirrored (a curved line, a hair)
//   walked        every place reached from this one over what the first two made of
//                 the picture, without the light changing: its own side of an edge,
//                 right up to the edge and along it
// standIns: how many places stood in for each (itself among them).
Planes columns(const Planes &stabilised, const RawFrame &frame, Grid *standIns = nullptr, int search = 10, int patch = 1, double agree = 1.5);
// All of it: a mosaic in, the cleaned mosaic out.
Grid cleanedMosaic(const Grid &mosaic, const RawFrame &frame, const NoiseModel &noise);
// The noise put on a mosaic again: what the sensor would have made of that light. seed: which draw.
Grid renoised(const Grid &mosaic, const NoiseModel &noise, quint32 seed);

// A RAW file cleaned and sharpened, as light: what the developing (light.h) makes a
// picture of, and can again with another Look as often as it is asked, at once.
struct CleanedLight {
    Grid srgb[3];               // linear sRGB, the frame's size, as the sensor has it (not turned)
    RawFrame frame;             // the file's, without its readings
    double gain = 1;            // how bright it starts out
    NoiseModel noise;           // what was measured
    double blur = 0;            // the camera's blur in photosites (0: too few clean edges to tell, so not sharpened)
    int edges = 0;              // how many edges said so
    QString error;              // why it is null, if it is
    bool isNull() const { return srgb[0].isNull(); }
};
// said: how far along it is, 0 to 100. stop: set from elsewhere to give up.
// A quarter of a minute or so of every core: not for the window's thread.
// keepIn: a project's folder, if the cleaning is to be kept there (below).
CleanedLight cleanLight(const QString &rawPath, Brightness brightness = Brightness::Camera, const std::function<void(int)> &said = {},
                        const std::atomic_bool *stop = nullptr, const QString &keepIn = QString());

// A cleaning kept. What takes the time is spent once: the cleaned readings and what
// the sharpening added to them are written to a file of the project's
// (.cleaned/x.arw.bbclean, a couple of times the RAW file's own size), and read back
// in a second or two. It is the file's as long as the file is as it was then.
QString keptCleaningPath(const QString &rawPath, const QString &projectPath);
bool hasKeptCleaning(const QString &rawPath, const QString &projectPath);
// The file's light from its kept cleaning. Null if it has none (or the file has changed since).
CleanedLight keptLight(const QString &rawPath, const QString &projectPath, Brightness brightness = Brightness::Camera);
// The file as it was (not cleaned, not sharpened, no Look), developed as bright as `gain`.
QImage originalPicture(const QString &rawPath, double gain);
// The file's light as it is, neither cleaned nor sharpened: for a picture of a file
// that was not cleaned, with its Look. A few seconds.
CleanedLight plainLight(const QString &rawPath, Brightness brightness = Brightness::Camera);

// A cleaning takes every core. One that somebody is waiting for (the lightbox's)
// comes before those that nobody is (the background's, see BackgroundCleaner):
// while a Foreground lives, the others give way.
struct Foreground {
    Foreground();
    ~Foreground();
    Foreground(const Foreground &) = delete;
    Foreground &operator=(const Foreground &) = delete;
};
bool foregroundCleaning();

// All of it, to a finished picture: upright, sRGB.
struct CleanOptions {
    Look look;                                      // what is done to its light and colour (light.h)
    Brightness brightness = Brightness::Camera;     // how bright it starts out
    bool original = false;                          // the file as it was, developed the same way, is wanted too
};
struct Cleaned {
    QImage picture;             // null if it could not be done (error says why)
    QImage original;            // as originalPicture() gives it, if it was asked for
    NoiseModel noise;
    double blur = 0;
    int edges = 0;
    QString error;
};
Cleaned cleanPicture(const QString &rawPath, const CleanOptions &options = {}, const std::function<void(int)> &said = {},
                     const std::atomic_bool *stop = nullptr);

}  // namespace bb
