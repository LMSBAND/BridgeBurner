// A clean picture's light and colour, set the way a mixing desk sets sound.
//
// A picture is one frame of signal with a great many samples, and what is done
// to its light is what a desk does to level:
//
//   exposure      gain
//   contrast      an expander about middle grey (or, turned down, a compressor)
//   highlights    a compressor on what is above middle grey
//   shadows       one on what is below it (turned up, it lifts them)
//   saturation    gain on colour
//   vibrance      upward compression of colour: the quiet colours are brought
//                 up, the loud ones left nearly alone
//   black point,  where the scale starts and ends: what is at or under the black
//   white point   point comes out black, what is at or over the white point full
//                 (a fader's trim at the bottom and the top)
//   film          saturation, as tape does it: each colour rolls off toward full
//                 instead of clipping, and not all three at the same level, so
//                 the brightest parts lean warm and the darkest cool (turned
//                 down: the other way about), and black is lifted a little
//   the mixer     an equaliser whose bands are colours, not pitches: for each of
//                 eight (red, orange, yellow, green, aqua, blue, purple,
//                 magenta) the hue is turned, the colour made more or less of,
//                 and the light raised or lowered; what is grey is in no band
//   vignette      gain that falls away from the middle of the frame (or, turned
//                 down, rises): the corners two stops darker at the most
//
// The compressors do not work from each sample's own level: that would flatten
// the picture's detail along with its light. They are keyed, as LMS's are, by a
// tracker of density: how much is going on at each place, at the fine scale
// against a floor. Where a place is sparse (sky, a wall, skin) the light the
// compressors see is the smoothed light around it; where it is dense (an edge,
// texture) it follows the picture. So the gain changes smoothly across what is
// smooth and sharply only where the picture does, the detail riding on top
// untouched, and no halo round an edge.
#pragma once

#include "grid.h"
#include "raw.h"

#include <QImage>
#include <QJsonObject>
#include <QPointF>

#include <vector>

namespace bb {

struct Look {
    double exposure = 0;                                // stops
    double contrast = 0, highlights = 0, shadows = 0;   // each -1 to 1; 0 leaves it alone
    double warmth = 0, tint = 0;                        // -1 (cooler, greener) to 1 (warmer, more magenta)
    double vibrance = 0, saturation = 0;                // -1 to 1
    double vignette = 0;                                // -1 (the corners lighter) to 1 (darker)
    double film = 0;                                    // -1 (cool highlights, warm shadows) to 1 (warm highlights, cool shadows)
    double blacks = 0;                                  // -1 (black lifted to grey) to 1 (black a quarter of the way up)
    double whites = 0;                                  // -1 (white dulled) to 1 (white a quarter of the way down)
    // Turned and levelled: so many quarter turns clockwise (0 to 3), then turned by `angle` degrees
    // (clockwise; -45 to 45) to set a horizon level, and cut down to the largest picture of its
    // own shape that the turned one holds, so no corner is empty.
    int quarter = 0;
    double angle = 0;
    // Where a place of the upright picture (W x H dots) is in the turned and levelled one, and back
    // (both as shares of each); and how much wider a share of the upright picture's width is there.
    QPointF toTurned(QPointF upright, double W, double H) const;
    QPointF fromTurned(QPointF turned, double W, double H) const;
    double turnedScale(double W, double H) const;
    double crop[4] = {0, 0, 1, 1};                      // the part that is kept, of the turned picture: left, top, right, bottom (0 to 1)
    // The mixer: for each band of colour, its hue turned (-1 to 1: a twelfth of the way round either
    // way), its colour (-1 none of it, 1 twice as much), its light (-1 a stop down, 1 a stop up).
    enum { Bands = 8 };
    double mix[Bands][4] = {};          // (and its contrast: -1 its lights and darks brought together, 1 pushed apart)
    static const char *bandName(int band);      // "red", "orange"... as the project keeps them
    static double bandHue(int band);            // where it is round the wheel, in degrees
    bool isMixed() const;
    // Spots that are healed: a dot (dust, a speck) filled in from a piece of the picture near it
    // that looks like what is round the dot. Each is where it is in the upright, uncropped picture
    // (0 to 1 across and down) and how large (its radius, as a share of that picture's width).
    struct Spot {
        double x = 0, y = 0, r = 0;
    };
    std::vector<Spot> heal;
    // Spotlights: a face found in the photo, with its own light and detail, and its eyes' (each
    // -1 to 1). Where it is: the middle of the face's square in the upright, uncropped picture,
    // and the square's side as a share of that picture's width. Only those that ask for
    // something are kept.
    struct Spotlight {
        double x = 0, y = 0, size = 0;
        double light = 0, detail = 0, eyeLight = 0, eyeDetail = 0;
        bool asks() const { return light != 0 || detail != 0 || eyeLight != 0 || eyeDetail != 0; }
    };
    std::vector<Spotlight> spotlights;
    bool isCropped() const { return crop[0] > 0 || crop[1] > 0 || crop[2] < 1 || crop[3] < 1; }

    bool isPlain() const;                               // nothing is asked for
    QJsonObject toJson() const;
    static Look fromJson(const QJsonObject &json);
};

// How bright a developed picture starts out, before the Look.
enum class Brightness {
    Camera,     // as the camera showed it: its own JPEG, in the file, is matched
    Fill,       // stretched until the brightest hundredth is white
    Sensor,     // as counted: a full photosite is white
};
Brightness cleanBrightness();                   // (kept in the settings)

// How a picture's light is spread: how many of its dots are at each of the 256
// levels of red, green and blue (a meter, as a desk has for level), and what
// share of them are clipped: with nothing left in them (under), or full in some
// colour (over). Read from every few dots of a large picture: it is a meter.
struct Tally {
    quint32 red[256] = {}, green[256] = {}, blue[256] = {};
    quint32 counted = 0;
    double under = 0, over = 0;         // shares, 0 to 1
};
Tally tallyOf(const QImage &picture);
// What counts as clipped in a finished picture's dot: every colour at 1 or less; any colour at 254 or more.
inline bool clippedUnder(QRgb c) { return qRed(c) <= 1 && qGreen(c) <= 1 && qBlue(c) <= 1; }
inline bool clippedOver(QRgb c) { return qRed(c) >= 254 || qGreen(c) >= 254 || qBlue(c) >= 254; }
void setCleanBrightness(Brightness mode);
bool cleanSideBySide();                         // whether a RAW file's Quick JPG has the original put beside it
void setCleanSideBySide(bool on);
// Cleaning behind the window's back: while a project is open, its RAW files taken
// at this ISO or above are cleaned (clean.h) one after another, and kept so.
bool backgroundClean();
void setBackgroundClean(bool on);
int backgroundCleanIso();
void setBackgroundCleanIso(int iso);

// RawFile::linear()'s picture (the camera's own colours) made linear sRGB, in place.
void toSrgb(Grid rgb[3], const RawFrame &frame);
// What a linear sRGB picture is multiplied by to start with. cameras: the JPEG the
// camera put in the file, for Brightness::Camera (null: it has none, and Fill is used).
double baseGain(const Grid srgb[3], Brightness mode, const QImage &cameras = QImage());
// The density tracker: 0 where a picture is sparse at the scale of `radius`, 1
// where it is dense. And the picture as the compressors are to see it.
Grid density(const Grid &x, int radius, double floor, Grid *keyed = nullptr);
// The finished picture: sRGB, 8 bits, upright.
QImage developed(const Grid srgb[3], const RawFrame &frame, double gain, const Look &look);

Grid shrunk(const Grid &x, int by);             // every `by` x `by` made one

}  // namespace bb
