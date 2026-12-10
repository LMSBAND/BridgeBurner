#include "light.h"

#include "sharpen.h"

#include <QSettings>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace bb {

bool Look::isPlain() const
{
    return exposure == 0 && contrast == 0 && highlights == 0 && shadows == 0 && warmth == 0 && tint == 0 && vibrance == 0 && saturation == 0
           && vignette == 0;
}

QJsonObject Look::toJson() const
{
    QJsonObject j;
    const auto put = [&j](const char *key, double v) {
        if (v != 0)
            j[key] = v;
    };
    put("exposure", exposure);
    put("contrast", contrast);
    put("highlights", highlights);
    put("shadows", shadows);
    put("warmth", warmth);
    put("tint", tint);
    put("vibrance", vibrance);
    put("saturation", saturation);
    put("vignette", vignette);
    return j;
}

Look Look::fromJson(const QJsonObject &j)
{
    Look l;
    const auto get = [&j](const char *key, double most) { return qBound(-most, j.value(key).toDouble(), most); };
    l.exposure = get("exposure", 4);
    l.contrast = get("contrast", 1);
    l.highlights = get("highlights", 1);
    l.shadows = get("shadows", 1);
    l.warmth = get("warmth", 1);
    l.tint = get("tint", 1);
    l.vibrance = get("vibrance", 1);
    l.saturation = get("saturation", 1);
    l.vignette = get("vignette", 1);
    return l;
}

Brightness cleanBrightness()
{
    const QString said = QSettings().value("clean_brightness", "camera").toString();
    return said == "fill" ? Brightness::Fill : said == "sensor" ? Brightness::Sensor : Brightness::Camera;
}

void setCleanBrightness(Brightness mode)
{
    QSettings().setValue("clean_brightness", mode == Brightness::Fill ? "fill" : mode == Brightness::Sensor ? "sensor" : "camera");
}

bool cleanSideBySide()
{
    return QSettings().value("clean_side_by_side", false).toBool();
}

void setCleanSideBySide(bool on)
{
    QSettings().setValue("clean_side_by_side", on);
}

bool backgroundClean()
{
    return QSettings().value("background_clean", false).toBool();
}

void setBackgroundClean(bool on)
{
    QSettings().setValue("background_clean", on);
}

int backgroundCleanIso()
{
    return qBound(0, QSettings().value("background_clean_iso", 1600).toInt(), 409600);     // (0: every file, those that do not say too)
}

void setBackgroundCleanIso(int iso)
{
    QSettings().setValue("background_clean_iso", iso);
}

Grid shrunk(const Grid &x, int by)
{
    if (by <= 1)
        return x;
    Grid out(x.w / by, x.h / by);
    shareOut(out.h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            float *dst = out.row(y);
            for (int c = 0; c < out.w; ++c) {
                double sum = 0;
                for (int j = 0; j < by; ++j) {
                    const float *src = x.row(y * by + j) + c * by;
                    for (int i = 0; i < by; ++i)
                        sum += src[i];
                }
                dst[c] = float(sum / (by * by));
            }
        }
    });
    return out;
}

void toSrgb(Grid rgb[3], const RawFrame &frame)
{
    // sRGB to the camera's colours is the file's matrix after sRGB to XYZ; each row made to
    // add up to 1, since the picture is white balanced already (white is white); and that undone.
    static const double xyzFromSrgb[3][3] = {{0.4124564, 0.3575761, 0.1804375}, {0.2126729, 0.7151522, 0.0721750}, {0.0193339, 0.1191920, 0.9503041}};
    double m[3][3];
    for (int i = 0; i < 3; ++i) {
        double sum = 0;
        for (int j = 0; j < 3; ++j) {
            m[i][j] = 0;
            for (int k = 0; k < 3; ++k)
                m[i][j] += double(frame.camXyz[i][k]) * xyzFromSrgb[k][j];
            sum += m[i][j];
        }
        if (sum == 0)
            return;         // the file does not say its colours: they are left as the camera's
        for (int j = 0; j < 3; ++j)
            m[i][j] /= sum;
    }
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                       + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (det == 0)
        return;
    float inv[3][3];
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const int a = (j + 1) % 3, b = (j + 2) % 3, c = (i + 1) % 3, d = (i + 2) % 3;
            inv[i][j] = float((m[a][c] * m[b][d] - m[a][d] * m[b][c]) / det);
        }
    }
    shareOut(rgb[0].h, [&](int from, int to) {
        for (size_t k = size_t(from) * rgb[0].w, end = size_t(to) * rgb[0].w; k < end; ++k) {
            const float r = rgb[0].v[k], g = rgb[1].v[k], b = rgb[2].v[k];
            rgb[0].v[k] = inv[0][0] * r + inv[0][1] * g + inv[0][2] * b;
            rgb[1].v[k] = inv[1][0] * r + inv[1][1] * g + inv[1][2] * b;
            rgb[2].v[k] = inv[2][0] * r + inv[2][1] * g + inv[2][2] * b;
        }
    });
}

namespace {

inline float luminance(float r, float g, float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }

double quantileOf(std::vector<float> &v, double q)
{
    if (v.empty())
        return 0;
    const size_t at = std::min(v.size() - 1, size_t(q * double(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + long(at), v.end());
    return v[at];
}

}  // namespace

double baseGain(const Grid srgb[3], Brightness mode, const QImage &cameras)
{
    if (mode == Brightness::Sensor || srgb[0].isNull())
        return 1.0;
    const size_t step = std::max<size_t>(1, srgb[0].v.size() / 400000);       // a sample of the picture is enough
    if (mode == Brightness::Camera && !cameras.isNull()) {
        // The middle of the camera's own picture, as light (its JPEG's curve undone), against the middle of this one.
        const QImage small = cameras.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
        std::vector<float> theirs, ours;
        const auto light = [](int v) {
            const float c = float(v) / 255.0f;
            return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        };
        for (int y = 0; y < small.height(); ++y) {
            const uchar *line = small.constScanLine(y);
            for (int x = 0; x < small.width(); ++x)
                theirs.push_back(luminance(light(line[3 * x]), light(line[3 * x + 1]), light(line[3 * x + 2])));
        }
        for (size_t k = 0; k < srgb[0].v.size(); k += step)
            ours.push_back(luminance(srgb[0].v[k], srgb[1].v[k], srgb[2].v[k]));
        const double a = quantileOf(theirs, 0.5), b = quantileOf(ours, 0.5);
        if (a > 0 && b > 0)
            return qBound(0.125, a / b, 32.0);
    }
    // the brightest hundredth, of whichever colour has it brightest
    double white = 0;
    for (int c = 0; c < 3; ++c) {
        std::vector<float> sample;
        for (size_t k = 0; k < srgb[c].v.size(); k += step)
            sample.push_back(srgb[c].v[k]);
        white = std::max(white, quantileOf(sample, 0.99));
    }
    return white > 0 ? qBound(0.125, 1.0 / white, 32.0) : 1.0;
}

Grid density(const Grid &x, int radius, double floor, Grid *keyed)
{
    // What is going on at each place: how far the picture strays from its own mean there
    // (its variance over the square), against the floor. As a share: 0 sparse, 1 dense.
    const Grid mean = boxMean(x, radius);
    Grid squares(x.w, x.h);
    for (size_t k = 0; k < x.v.size(); ++k)
        squares.v[k] = x.v[k] * x.v[k];
    const Grid meanSquare = boxMean(squares, radius);
    Grid dense(x.w, x.h), rest(x.w, x.h);
    for (size_t k = 0; k < x.v.size(); ++k) {
        const float variance = std::max(meanSquare.v[k] - mean.v[k] * mean.v[k], 0.0f);
        dense.v[k] = variance / (variance + float(floor));
        rest.v[k] = (1 - dense.v[k]) * mean.v[k];
    }
    if (keyed) {
        // Where dense, the picture itself; where sparse, the mean around it; each place's
        // say evened out over the square. (He, Sun and Tang's guided filter, guided by itself.)
        const Grid a = boxMean(dense, radius), b = boxMean(rest, radius);
        *keyed = Grid(x.w, x.h);
        for (size_t k = 0; k < x.v.size(); ++k)
            keyed->v[k] = a.v[k] * x.v[k] + b.v[k];
    }
    return dense;
}

QImage developed(const Grid srgb[3], const RawFrame &frame, double gain, const Look &look)
{
    const int w = srgb[0].w, h = srgb[0].h;
    if (w == 0 || h == 0)
        return QImage();
    // gain, and warmth and tint as gain a colour
    const float gr = float(gain * std::pow(2.0, 0.5 * look.warmth + 0.15 * look.tint));
    const float gg = float(gain * std::pow(2.0, -0.3 * look.tint));
    const float gb = float(gain * std::pow(2.0, -0.5 * look.warmth + 0.15 * look.tint));

    // The light, in stops; and, if a compressor is in use, the light as it is to see it.
    const bool compress = look.highlights != 0 || look.shadows != 0;
    const float middle = std::log2(0.18f);
    Grid stops, keyed;
    if (compress) {
        stops = Grid(w, h);
        shareOut(h, [&](int from, int to) {
            for (size_t k = size_t(from) * w, end = size_t(to) * w; k < end; ++k)
                stops.v[k] = std::log2(std::max(luminance(srgb[0].v[k] * gr, srgb[1].v[k] * gg, srgb[2].v[k] * gb), 1e-6f));
        });
        density(stops, std::max(4, std::max(w, h) / 50), 0.16, &keyed);       // (the floor: 0.4 of a stop, squared)
    }
    // Above middle grey a stop becomes `above` of a stop, below it `below`: the one ratio
    // giving way to the other over a knee about middle grey, so that each end moves and
    // the other stays where it was.
    const float above = float(1.0 + 0.5 * look.highlights), below = float(1.0 - 0.5 * look.shadows), knee = 0.75f;
    const float ratio = float(1.0 + 0.6 * look.contrast), lift = float(look.exposure);
    const float sat = float(1.0 + look.saturation), vib = float(look.vibrance);
    // The vignette: so many stops off at the corners, and less nearer the middle as the square
    // of how far out a place is (as light falls off a lens).
    const float corners = float(-2.0 * look.vignette), midX = 0.5f * float(w - 1), midY = 0.5f * float(h - 1);
    const float perCorner = 1.0f / std::max(midX * midX + midY * midY, 1.0f);

    QImage out(w, h, QImage::Format_RGB888);
    shareOut(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            uchar *line = out.scanLine(y);
            const size_t at = size_t(y) * w;
            for (int x = 0; x < w; ++x) {
                const size_t k = at + size_t(x);
                float r = srgb[0].v[k] * gr, g = srgb[1].v[k] * gg, b = srgb[2].v[k] * gb;
                float light = luminance(r, g, b);
                if (compress || ratio != 1 || lift != 0) {
                    const float was = std::log2(std::max(light, 1e-6f));
                    float seen = was - middle, detail = 0;
                    if (compress) {
                        seen = keyed.v[k] - middle;
                        detail = was - keyed.v[k];
                        seen *= below + (above - below) / (1 + std::exp(-seen / knee));
                    }
                    const float now = middle + ratio * (seen + detail) + lift;
                    const float by = std::exp2(now - was);
                    r *= by;
                    g *= by;
                    b *= by;
                    light *= by;
                }
                if (corners != 0) {
                    const float dx = float(x) - midX, dy = float(y) - midY;
                    const float by = std::exp2(corners * (dx * dx + dy * dy) * perCorner);
                    r *= by;
                    g *= by;
                    b *= by;
                    light *= by;
                }
                if (sat != 1 || vib != 0) {
                    // how loud the colour is already: 0 grey, 1 as pure as can be
                    const float top = std::max({r, g, b, 1e-6f}), bottom = std::max(std::min({r, g, b}), 0.0f);
                    const float loud = (top - bottom) / top;
                    const float by = std::max(0.0f, sat * (1 + vib * (1 - loud)));
                    r = light + by * (r - light);
                    g = light + by * (g - light);
                    b = light + by * (b - light);
                }
                // to the screen: clipped, and the curve a screen expects (the one LibRaw uses)
                const auto shown = [](float v) {
                    v = std::min(std::max(v, 0.0f), 1.0f);
                    v = v < 0.018f ? 4.5f * v : 1.099f * std::pow(v, 0.45f) - 0.099f;
                    return uchar(std::lround(v * 255.0f));
                };
                line[3 * x] = shown(r);
                line[3 * x + 1] = shown(g);
                line[3 * x + 2] = shown(b);
            }
        }
    });
    return frame.turn ? out.transformed(QTransform().rotate(frame.turn)) : out;
}

}  // namespace bb
