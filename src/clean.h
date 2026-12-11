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
// That is asked of every place near every place, which is slow, and most of a
// picture does not need it: it is surface, noise about light that is level or
// changes evenly, and can be recognised as that a whole square at a time
// (surfaces.cpp). So the surfaces are found first, and the look-alikes only
// for what they leave: detail, edges, and whatever might be either. How good
// a cleaning is, and how quick, is measured by tools/cleancheck.cpp --judge.
//
// The sharpening is in sharpen.h. Both were worked out and measured in Python
// first (MontySAI/experiments/denoise): the look-alikes follow that, stage for
// stage.
#pragma once

#include "grid.h"
#include "light.h"
#include "raw.h"

#include <QImage>

#include <atomic>
#include <functional>
#include <vector>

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
// The surfaces (surfaces.cpp): what of the picture is noise on an even surface and nothing
// else, recognised as that, a square at a time, and made of the squares' own planes. For
// most of a picture that is all the cleaning there is to do, and it costs little.
// lattices: how many sizes of square (8, 16, 32... places a side). standIns: how many
// readings stood in for each place (1: nobody spoke for it). shares: how much of the picture
// nobody spoke for, then how much each size was the largest to speak for.
// detail: how far off the squares about each place are, on the whole: next to nothing where the picture is blurred or bare, 1 and more where it is in focus.
Planes surfaces(const Planes &stabilised, Grid *standIns = nullptr, int lattices = 3, double agree = 1.5, double dissent = 6.0,
                std::vector<double> *shares = nullptr, int speakFrom = 1, Grid *detail = nullptr);
// The cleaning as it is done now: the surfaces first; then, only where they left a place
// with fewer than `enough` standing in for it (detail, edges), the look-alikes as columns()
// finds them: squares, turned (where there are still fewer than turnedBelow), walked.
// Going easy. What is in focus has detail all over it, some of it too faint to tell from
// noise a place at a time, and a cleaning takes that with the noise. What is blurred has
// none to lose. So where the picture is in focus about a place (surfaces() says), the
// cleaning is held back: up to `ease` of what it would take off is left on. Nothing is
// held back where it is not: a blurred background is cleaned as hard as ever.
// easeGiven: how much to leave at each place, if that is settled already (a cleaning done
// again must leave what the first one left). easeMade: what was settled here.
Planes columnsQuick(const Planes &stabilised, const RawFrame &frame, Grid *standIns = nullptr, float enough = 1024, int search = 10, double agree = 1.5,
                    int lattices = 4, double turnedBelow = 20, double surfacesAgree = 1.5, int plenty = 200, double ease = 0.3,
                    const Grid *easeGiven = nullptr, Grid *easeMade = nullptr);
// All of it: a mosaic in, the cleaned mosaic out.
// easeGiven, easeMade: as columnsQuick() has them.
Grid cleanedMosaic(const Grid &mosaic, const RawFrame &frame, const NoiseModel &noise, const Grid *easeGiven = nullptr, Grid *easeMade = nullptr);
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
// A picture that is not a RAW file (a JPEG...), as light: upright, its curve undone as developed()
// puts it back on, so that developed with no Look it is the picture as it was. bound: no larger
// than so many dots along its longer side (0: as it is).
CleanedLight pictureLight(const QString &path, int bound = 0);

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
