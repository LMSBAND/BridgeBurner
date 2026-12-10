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

namespace bb {

struct Look {
    double exposure = 0;                                // stops
    double contrast = 0, highlights = 0, shadows = 0;   // each -1 to 1; 0 leaves it alone
    double warmth = 0, tint = 0;                        // -1 (cooler, greener) to 1 (warmer, more magenta)
    double vibrance = 0, saturation = 0;                // -1 to 1
    double vignette = 0;                                // -1 (the corners lighter) to 1 (darker)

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
