#include "light.h"

#include "sharpen.h"

#include <QJsonArray>
#include <QPointF>
#include <QSettings>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace bb {

const char *Look::bandName(int band)
{
    static const char *names[Bands] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
    return names[qBound(0, band, int(Bands) - 1)];
}

double Look::bandHue(int band)
{
    static const double hues[Bands] = {0, 30, 60, 120, 180, 240, 280, 320};
    return hues[qBound(0, band, int(Bands) - 1)];
}

bool Look::isMixed() const
{
    for (const auto &band : mix) {
        if (band[0] != 0 || band[1] != 0 || band[2] != 0 || band[3] != 0)
            return true;
    }
    return false;
}

// The picture after its quarter turns (wq x hq dots), and the share of it kept once levelled.
static void turnedFrame(const Look &l, double W, double H, double *wq, double *hq, double *kept)
{
    const bool side = l.quarter % 2;
    *wq = side ? H : W;
    *hq = side ? W : H;
    const double a = std::fabs(l.angle) * M_PI / 180, c = std::cos(a), sn = std::sin(a);
    *kept = std::min(*wq / (*wq * c + *hq * sn), *hq / (*wq * sn + *hq * c));
}

QPointF Look::toTurned(QPointF up, double W, double H) const
{
    double wq, hq, kept;
    turnedFrame(*this, W, H, &wq, &hq, &kept);
    // the quarter turns (clockwise), as shares
    QPointF q = up;
    for (int k = 0; k < quarter; ++k)
        q = QPointF(1 - q.y(), q.x());
    // ...then the level: about the middle, in dots, clockwise
    const double a = angle * M_PI / 180, c = std::cos(a), sn = std::sin(a);
    const double dx = (q.x() - 0.5) * wq, dy = (q.y() - 0.5) * hq;
    const double rx = dx * c - dy * sn, ry = dx * sn + dy * c;
    return QPointF(rx / (kept * wq) + 0.5, ry / (kept * hq) + 0.5);
}

QPointF Look::fromTurned(QPointF t, double W, double H) const
{
    double wq, hq, kept;
    turnedFrame(*this, W, H, &wq, &hq, &kept);
    const double a = angle * M_PI / 180, c = std::cos(a), sn = std::sin(a);
    const double rx = (t.x() - 0.5) * kept * wq, ry = (t.y() - 0.5) * kept * hq;
    const double dx = rx * c + ry * sn, dy = -rx * sn + ry * c;
    QPointF q(dx / wq + 0.5, dy / hq + 0.5);
    for (int k = 0; k < quarter; ++k)
        q = QPointF(q.y(), 1 - q.x());
    return q;
}

double Look::turnedScale(double W, double H) const
{
    double wq, hq, kept;
    turnedFrame(*this, W, H, &wq, &hq, &kept);
    return W / (kept * wq);
}

bool Look::isPlain() const
{
    return exposure == 0 && contrast == 0 && highlights == 0 && shadows == 0 && warmth == 0 && tint == 0 && vibrance == 0 && saturation == 0
           && vignette == 0 && film == 0 && blacks == 0 && whites == 0 && !isCropped() && quarter == 0 && angle == 0 && heal.empty() && !isMixed()
           && std::none_of(spotlights.begin(), spotlights.end(), [](const Spotlight &s) { return s.asks(); });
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
    put("film", film);
    put("blacks", blacks);
    put("whites", whites);
    if (isCropped())
        j["crop"] = QJsonArray{crop[0], crop[1], crop[2], crop[3]};
    if (quarter)
        j["quarter"] = quarter;
    put("angle", angle);
    if (isMixed()) {
        QJsonObject bands;
        for (int i = 0; i < Bands; ++i) {
            if (mix[i][0] != 0 || mix[i][1] != 0 || mix[i][2] != 0 || mix[i][3] != 0)
                bands[bandName(i)] = QJsonArray{mix[i][0], mix[i][1], mix[i][2], mix[i][3]};
        }
        j["mix"] = bands;
    }
    QJsonArray lit;
    for (const Spotlight &s : spotlights) {
        if (s.asks())
            lit.append(QJsonArray{s.x, s.y, s.size, s.light, s.detail, s.eyeLight, s.eyeDetail});
    }
    if (!lit.isEmpty())
        j["spotlights"] = lit;
    if (!heal.empty()) {
        QJsonArray spots;
        for (const Spot &s : heal)
            spots.append(QJsonArray{s.x, s.y, s.r});
        j["heal"] = spots;
    }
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
    l.quarter = ((j.value("quarter").toInt() % 4) + 4) % 4;
    l.angle = get("angle", 45);
    l.film = get("film", 1);
    l.blacks = get("blacks", 1);
    l.whites = get("whites", 1);
    const QJsonObject bands = j.value("mix").toObject();
    for (int i = 0; i < Bands; ++i) {
        const QJsonArray a = bands.value(bandName(i)).toArray();
        for (int k = 0; k < a.size() && k < 4 && a.size() >= 3; ++k)
            l.mix[i][k] = qBound(-1.0, a[k].toDouble(), 1.0);
    }
    for (const QJsonValue &v : j.value("spotlights").toArray()) {
        const QJsonArray a = v.toArray();
        if (a.size() == 7 && l.spotlights.size() < 50) {
            Spotlight s;
            s.x = qBound(0.0, a[0].toDouble(), 1.0);
            s.y = qBound(0.0, a[1].toDouble(), 1.0);
            s.size = qBound(0.005, a[2].toDouble(), 1.0);
            s.light = qBound(-1.0, a[3].toDouble(), 1.0);
            s.detail = qBound(-1.0, a[4].toDouble(), 1.0);
            s.eyeLight = qBound(-1.0, a[5].toDouble(), 1.0);
            s.eyeDetail = qBound(-1.0, a[6].toDouble(), 1.0);
            l.spotlights.push_back(s);
        }
    }
    for (const QJsonValue &v : j.value("heal").toArray()) {
        const QJsonArray a = v.toArray();
        if (a.size() == 3 && l.heal.size() < 500)
            l.heal.push_back(Spot{qBound(0.0, a[0].toDouble(), 1.0), qBound(0.0, a[1].toDouble(), 1.0), qBound(0.0005, a[2].toDouble(), 0.1)});
    }
    const QJsonArray kept = j.value("crop").toArray();
    if (kept.size() == 4) {
        double c[4];
        for (int i = 0; i < 4; ++i)
            c[i] = qBound(0.0, kept[i].toDouble(), 1.0);
        if (c[2] - c[0] >= 0.02 && c[3] - c[1] >= 0.02)       // (a crop to nothing is no crop)
            std::copy(c, c + 4, l.crop);
    }
    return l;
}

Tally tallyOf(const QImage &picture)
{
    Tally t;
    if (picture.isNull())
        return t;
    const QImage rgb = picture.format() == QImage::Format_RGB32 || picture.format() == QImage::Format_ARGB32 ? picture : picture.convertToFormat(QImage::Format_RGB32);
    const int step = qMax(1, qMax(rgb.width(), rgb.height()) / 1000);       // (about a million dots at the most)
    quint32 under = 0, over = 0;
    for (int y = 0; y < rgb.height(); y += step) {
        const QRgb *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < rgb.width(); x += step) {
            const QRgb c = line[x];
            ++t.red[qRed(c)];
            ++t.green[qGreen(c)];
            ++t.blue[qBlue(c)];
            under += clippedUnder(c);
            over += clippedOver(c);
            ++t.counted;
        }
    }
    if (t.counted) {
        t.under = double(under) / t.counted;
        t.over = double(over) / t.counted;
    }
    return t;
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
        // The middle of the camera's own picture, as light, against the middle of this one. Its curve is
        // undone as the one this picture is shown through (developed()'s, LibRaw's), not as sRGB's: undone
        // as sRGB's, the two came out matched in light but this one, shown through the other curve, a
        // tenth darker in the middle than the camera's.
        const QImage small = cameras.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
        std::vector<float> theirs, ours;
        const auto light = [](int v) {
            const float c = float(v) / 255.0f;
            return c < 0.081f ? c / 4.5f : std::pow((c + 0.099f) / 1.099f, 1.0f / 0.45f);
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

// A spot healed: of the pieces of the picture near it, the one whose surroundings look most
// like the spot's own surroundings (a ring round it; how light the two are on the whole is not
// held against it) is laid over the spot, brought to the ring's own level, with a soft edge.
// The spotlights: in each face, and in each of its eyes, the light raised or lowered, and the
// detail drawn out (each place pulled away from the mean of those about it) or, turned down,
// softened toward it. With a soft edge, so nothing shows where it stops.
static void spotlightPass(Grid rgb[3], int turn, const std::vector<Look::Spotlight> &lights)
{
    const int w = rgb[0].w, h = rgb[0].h;
    const bool onSide = turn == 90 || turn == 270;
    // (from the upright picture to the grid as the sensor has it: a place, and a way across and down)
    const auto place = [&](double ux, double uy) {
        return turn == 90 ? QPointF(uy * w, (1 - ux) * h) : turn == 270 ? QPointF((1 - uy) * w, ux * h) : turn == 180 ? QPointF((1 - ux) * w, (1 - uy) * h) : QPointF(ux * w, uy * h);
    };
    const auto way = [&](double dx, double dy) {      // (in dots of the upright picture)
        return turn == 90 ? QPointF(dy, -dx) : turn == 270 ? QPointF(-dy, dx) : turn == 180 ? QPointF(-dx, -dy) : QPointF(dx, dy);
    };
    for (const Look::Spotlight &lit : lights) {
        if (!lit.asks())
            continue;
        const double side = lit.size * (onSide ? h : w);        // (the face's square, in dots)
        const QPointF middle = place(lit.x, lit.y);
        struct Region {
            QPointF at;
            double rx, ry, gain, detail;
        };
        std::vector<Region> regions;
        const QPointF faceR = onSide ? QPointF(0.8 * side, 0.62 * side) : QPointF(0.62 * side, 0.8 * side);
        if (lit.light != 0 || lit.detail != 0)
            regions.push_back({middle, faceR.x(), faceR.y(), std::exp2(0.8 * lit.light), 1.5 * lit.detail});
        if (lit.eyeLight != 0 || lit.eyeDetail != 0) {
            for (const double across : {-0.17, 0.17}) {
                const QPointF eye = middle + way(across * side, -0.12 * side);
                regions.push_back({eye, 0.08 * side, 0.06 * side, std::exp2(0.5 * lit.eyeLight), 2.0 * lit.eyeDetail});
            }
        }
        for (const Region &r : regions) {
            const double reach = r.rx < 0.2 * side ? 2.2 : 1.35;      // (the soft edge: from the region out to this many times it; an eye's is long, so no disc shows)
            const int x0 = std::max(0, int(r.at.x() - reach * r.rx)), x1 = std::min(w - 1, int(r.at.x() + reach * r.rx) + 1);
            const int y0 = std::max(0, int(r.at.y() - reach * r.ry)), y1 = std::min(h - 1, int(r.at.y() + reach * r.ry) + 1);
            if (x1 <= x0 || y1 <= y0)
                continue;
            const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
            const int blur = std::max(1, int(std::lround(side / 70)));
            // The detail is of the light only (each place's light pulled away from the mean of that about
            // it, every colour by the same share): drawn out per colour, the noise in each became speckle.
            std::vector<float> light(size_t(bw) * bh), across(size_t(bw) * bh), about(size_t(bw) * bh);
            for (int y = 0; y < bh; ++y) {
                for (int x = 0; x < bw; ++x)
                    light[size_t(y) * bw + x] = 0.2126f * rgb[0].at(y0 + y, x0 + x) + 0.7152f * rgb[1].at(y0 + y, x0 + x) + 0.0722f * rgb[2].at(y0 + y, x0 + x);
            }
            if (r.detail != 0) {
                for (int y = 0; y < bh; ++y) {
                    double sum = 0;
                    int n = 0;
                    for (int x = -blur; x < bw + blur; ++x) {
                        const int in = x + blur;
                        if (in < bw) {
                            sum += light[size_t(y) * bw + in];
                            ++n;
                        }
                        if (x - blur - 1 >= 0) {
                            sum -= light[size_t(y) * bw + x - blur - 1];
                            --n;
                        }
                        if (x >= 0 && x < bw)
                            across[size_t(y) * bw + x] = float(sum / std::max(1, n));
                    }
                }
                for (int x = 0; x < bw; ++x) {
                    double sum = 0;
                    int n = 0;
                    for (int y = -blur; y < bh + blur; ++y) {
                        const int in = y + blur;
                        if (in < bh) {
                            sum += across[size_t(in) * bw + x];
                            ++n;
                        }
                        if (y - blur - 1 >= 0) {
                            sum -= across[size_t(y - blur - 1) * bw + x];
                            --n;
                        }
                        if (y >= 0 && y < bh)
                            about[size_t(y) * bw + x] = float(sum / std::max(1, n));
                    }
                }
            }
            // (what is only grain is left alone: a place is drawn out by as much as it stands off from
            // what is about it beyond what most places in the region do, which is the grain's size)
            float grain = 0;
            if (r.detail > 0) {
                std::vector<float> off;
                off.reserve(light.size());
                for (size_t i = 0; i < light.size(); ++i)
                    off.push_back(std::fabs(light[i] - about[i]) / std::max(light[i], 1e-5f));
                std::nth_element(off.begin(), off.begin() + off.size() / 2, off.end());
                grain = 1.5f * off[off.size() / 2];
            }
            for (int y = 0; y < bh; ++y) {
                for (int x = 0; x < bw; ++x) {
                    const double dx = (x0 + x - r.at.x()) / r.rx, dy = (y0 + y - r.at.y()) / r.ry;
                    const double d = std::sqrt(dx * dx + dy * dy);
                    if (d >= reach)
                        continue;
                    double t = d <= 1 ? 1.0 : (reach - d) / (reach - 1);
                    t = t * t * (3 - 2 * t);
                    const size_t i = size_t(y) * bw + x;
                    double by = r.gain;
                    if (r.detail != 0 && light[i] > 1e-5f) {
                        double off = (light[i] - about[i]) / light[i];
                        if (r.detail > 0)
                            off = off > 0 ? std::max(0.0, off - grain) : std::min(0.0, off + grain);
                        by *= std::max(0.0, 1.0 + r.detail * off);
                    }
                    const double k = 1 + t * (by - 1);
                    for (int c = 0; c < 3; ++c)
                        rgb[c].at(y0 + y, x0 + x) = float(rgb[c].at(y0 + y, x0 + x) * k);
                }
            }
        }
    }
}

static void healSpots(Grid rgb[3], int turn, const std::vector<Look::Spot> &spots)
{
    const int w = rgb[0].w, h = rgb[0].h;
    const bool onSide = turn == 90 || turn == 270;
    for (const Look::Spot &spot : spots) {
        // where it is as the sensor has the picture
        const double gx = turn == 90 ? spot.y * w : turn == 270 ? (1 - spot.y) * w : turn == 180 ? (1 - spot.x) * w : spot.x * w;
        const double gy = turn == 90 ? (1 - spot.x) * h : turn == 270 ? spot.x * h : turn == 180 ? (1 - spot.y) * h : spot.y * h;
        const int cx = int(std::lround(gx)), cy = int(std::lround(gy));
        const int r = std::max(2, int(std::lround(spot.r * (onSide ? h : w))));
        const int soft = r + std::max(1, r / 4), ring = std::max(soft + 2, int(std::lround(1.9 * r)));
        if (cx - ring < 0 || cy - ring < 0 || cx + ring >= w || cy + ring >= h)
            continue;       // (at the very edge: left as it is)
        std::vector<std::pair<int, int>> about;
        const int thin = ring > 40 ? 2 : 1;
        for (int dy = -ring; dy <= ring; dy += thin) {
            for (int dx = -ring; dx <= ring; dx += thin) {
                const int d2 = dx * dx + dy * dy;
                if (d2 > soft * soft && d2 <= ring * ring)
                    about.emplace_back(dx, dy);
            }
        }
        const int reach = 8 * r, step = std::max(1, r / 3);
        double best = 1e300;
        int bx = 0, by = 0;
        float shift[3] = {0, 0, 0};
        for (int oy = -reach; oy <= reach; oy += step) {
            for (int ox = -reach; ox <= reach; ox += step) {
                if (ox * ox + oy * oy < (soft + ring) * (soft + ring))
                    continue;       // (it must not be the spot itself)
                const int sx = cx + ox, sy = cy + oy;
                if (sx - ring < 0 || sy - ring < 0 || sx + ring >= w || sy + ring >= h)
                    continue;
                double cost = 0;
                float mean[3];
                for (int c = 0; c < 3; ++c) {
                    double sum = 0, squares = 0;
                    for (const auto &at : about) {
                        const double d = double(rgb[c].at(sy + at.second, sx + at.first)) - rgb[c].at(cy + at.second, cx + at.first);
                        sum += d;
                        squares += d * d;
                    }
                    mean[c] = float(sum / about.size());
                    cost += squares - sum * sum / about.size();
                }
                if (cost < best) {
                    best = cost;
                    bx = ox;
                    by = oy;
                    std::copy(mean, mean + 3, shift);
                }
            }
        }
        if (best >= 1e300)
            continue;
        for (int dy = -soft; dy <= soft; ++dy) {
            for (int dx = -soft; dx <= soft; ++dx) {
                const double d = std::sqrt(double(dx * dx + dy * dy));
                if (d > soft)
                    continue;
                const float t = d <= r ? 1.0f : float((soft - d) / (soft - r));
                for (int c = 0; c < 3; ++c) {
                    float &to = rgb[c].at(cy + dy, cx + dx);
                    to += t * (rgb[c].at(cy + by + dy, cx + bx + dx) - shift[c] - to);
                }
            }
        }
    }
}

QImage developed(const Grid srgb[3], const RawFrame &frame, double gain, const Look &look)
{
    // (the spots healed first, in a copy: everything after works on the mended light)
    Grid mended[3];
    const Grid *light3 = srgb;
    const bool lit = std::any_of(look.spotlights.begin(), look.spotlights.end(), [](const Look::Spotlight &s) { return s.asks(); });
    if (!look.heal.empty() || lit) {
        for (int c = 0; c < 3; ++c)
            mended[c] = srgb[c];
        if (!look.heal.empty())
            healSpots(mended, frame.turn, look.heal);
        if (lit)
            spotlightPass(mended, frame.turn, look.spotlights);     // (after the healing: what was healed is lit as the rest is)
        light3 = mended;
    }
    const int w = light3[0].w, h = light3[0].h;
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
                stops.v[k] = std::log2(std::max(luminance(light3[0].v[k] * gr, light3[1].v[k] * gg, light3[2].v[k] * gb), 1e-6f));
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
    // The mixer: what each band asks for (as floats), and whether any asks for anything.
    const bool mixed = look.isMixed();
    float mixBy[Look::Bands][4], bandAt[Look::Bands + 1];
    for (int i = 0; i < Look::Bands; ++i) {
        for (int k = 0; k < 4; ++k)
            mixBy[i][k] = float(look.mix[i][k]);
        bandAt[i] = float(Look::bandHue(i));
    }
    bandAt[Look::Bands] = 360.0f;
    // Film: how much (0 to 1), and which way it leans (1 warm in the highlights, -1 cool).
    const float film = float(std::fabs(look.film)), lean = look.film < 0 ? -1.0f : 1.0f;
    // (each colour is let run straight up to its knee and rolls off above it toward full; red's knee is
    // higher than blue's when it leans warm, so that what is brightest keeps its red longest)
    const float shoulder[3] = {1.0f - 0.6f * film + 0.12f * film * lean, 1.0f - 0.6f * film, 1.0f - 0.6f * film - 0.12f * film * lean};
    const float low = float(0.25 * look.blacks), span = 1.0f / std::max(0.05f, float(1.0 - 0.25 * look.whites) - low);
    const float corners = float(-2.0 * look.vignette), midX = 0.5f * float(w - 1), midY = 0.5f * float(h - 1);
    const float perCorner = 1.0f / std::max(midX * midX + midY * midY, 1.0f);

    QImage out(w, h, QImage::Format_RGB888);
    shareOut(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            uchar *line = out.scanLine(y);
            const size_t at = size_t(y) * w;
            for (int x = 0; x < w; ++x) {
                const size_t k = at + size_t(x);
                float r = light3[0].v[k] * gr, g = light3[1].v[k] * gg, b = light3[2].v[k] * gb;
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
                if (film > 0) {
                    const float dark = (1.0f - std::min(1.0f, light)) * (1.0f - std::min(1.0f, light));
                    // the shadows lean the other way from the highlights, and black is lifted a little (a print's black is not black)
                    r = r * (1.0f - 0.10f * film * lean * dark) + 0.012f * film;
                    b = b * (1.0f + 0.14f * film * lean * dark) + 0.012f * film;
                    g += 0.012f * film;
                    float *each[3] = {&r, &g, &b};
                    for (int c = 0; c < 3; ++c) {
                        const float k = std::min(0.98f, shoulder[c]);
                        if (*each[c] > k)
                            *each[c] = k + (1.0f - k) * (1.0f - std::exp(-(*each[c] - k) / (1.0f - k)));
                    }
                    light = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                }
                if (mixed) {
                    const float top = std::max({r, g, b}), bottom = std::min({r, g, b}), spread = top - bottom;
                    // how much of a colour it is: grey is in no band, and what is nearly grey barely in one
                    float loud = top > 1e-6f ? spread / top : 0.0f;
                    loud = std::min(1.0f, std::max(0.0f, (loud - 0.04f) / 0.2f));
                    if (loud > 0) {
                        // where it is round the wheel
                        float hue = top == r ? (g - b) / spread : top == g ? 2.0f + (b - r) / spread : 4.0f + (r - g) / spread;
                        hue *= 60.0f;
                        if (hue < 0)
                            hue += 360.0f;
                        // the two bands it lies between, and how much of each it is
                        int below = Look::Bands - 1;
                        for (int i = 0; i < Look::Bands; ++i) {
                            if (hue >= bandAt[i] && hue < bandAt[i + 1]) {
                                below = i;
                                break;
                            }
                        }
                        const int above = (below + 1) % Look::Bands;
                        const float t = (hue - bandAt[below]) / (bandAt[below + 1] - bandAt[below]);
                        const float turn = loud * ((1 - t) * mixBy[below][0] + t * mixBy[above][0]);
                        const float more = loud * ((1 - t) * mixBy[below][1] + t * mixBy[above][1]);
                        const float lift = loud * ((1 - t) * mixBy[below][2] + t * mixBy[above][2]);
                        const float before = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                        // the colour apart from its grey: turned about the grey, and made more or less of
                        const float mid = (r + g + b) * (1.0f / 3.0f);
                        float cr = r - mid, cg = g - mid, cb = b - mid;
                        if (turn != 0) {
                            const float angle = turn * 0.5235988f, c = std::cos(angle), sn = std::sin(angle) * 0.57735027f;     // (30 degrees at the most)
                            const float nr = c * cr + sn * (cb - cg), ng = c * cg + sn * (cr - cb), nb = c * cb + sn * (cg - cr);
                            cr = nr;
                            cg = ng;
                            cb = nb;
                        }
                        const float by = std::max(0.0f, 1.0f + more);
                        r = std::max(0.0f, mid + by * cr);
                        g = std::max(0.0f, mid + by * cg);
                        b = std::max(0.0f, mid + by * cb);
                        // as light as it was (turning a colour must not change how bright it looks), then raised or lowered
                        const float after = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                        // ...and its lights and darks pushed apart, or brought together, about middle grey
                        const float apart = loud * ((1 - t) * mixBy[below][3] + t * mixBy[above][3]);
                        const float lifted = before * std::exp2(lift);
                        const float spreadBy = apart != 0 ? std::pow(std::max(lifted, 1e-5f) / 0.18f, apart) : 1.0f;
                        const float gain = (after > 1e-6f ? before / after : 1.0f) * std::exp2(lift) * spreadBy;
                        r *= gain;
                        g *= gain;
                        b *= gain;
                        light = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                    }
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
                const auto shown = [low, span](float v) {
                    v = std::min(std::max(v, 0.0f), 1.0f);
                    v = v < 0.018f ? 4.5f * v : 1.099f * std::pow(v, 0.45f) - 0.099f;
                    v = std::min(std::max((v - low) * span, 0.0f), 1.0f);       // the black and white points, on the screen's own scale
                    return v * 255.0f;
                };
                // Dither, as for sound: a picture this clean, cut to 256 levels, shows the cuts as
                // contour lines across anything that changes slowly. So each dot is rounded up or
                // down by a threshold of its own, and the thresholds are laid out so that any few
                // dots side by side hold every threshold between them: their average comes out as
                // the light really was, to a fraction of a level, and what is left is a grain at the
                // finest scale there is (noise shaping, where plain dither would be hiss). The same
                // threshold serves a dot's three colours, each rounded about its own value: every
                // colour is right on the average, and grey stays grey.
                const float across = 0.06711056f * float(x) + 0.00583715f * float(y);
                const float spun = 52.9829189f * (across - std::floor(across));
                const float threshold = spun - std::floor(spun);        // 0 to 1
                const auto level = [threshold](float v) { return uchar(std::min(255.0f, std::max(0.0f, std::floor(v + threshold)))); };
                line[3 * x] = level(shown(r));
                line[3 * x + 1] = level(shown(g));
                line[3 * x + 2] = level(shown(b));
            }
        }
    });
    QImage upright = frame.turn ? out.transformed(QTransform().rotate(frame.turn)) : out;
    // turned and levelled, and cut down to what the turned picture holds
    if (look.quarter || look.angle != 0) {
        const double W = upright.width(), H = upright.height();
        if (look.quarter)
            upright = upright.transformed(QTransform().rotate(90 * look.quarter));
        if (look.angle != 0) {
            double wq, hq, kept;
            turnedFrame(look, W, H, &wq, &hq, &kept);
            const QImage turned = upright.transformed(QTransform().rotate(look.angle), Qt::SmoothTransformation);
            const int kw = std::max(1, int(std::floor(kept * wq))), kh = std::max(1, int(std::floor(kept * hq)));
            upright = turned.copy(QRect((turned.width() - kw) / 2, (turned.height() - kh) / 2, kw, kh)).convertToFormat(QImage::Format_RGB888);
        }
    }
    if (!look.isCropped())
        return upright;
    const int x0 = int(std::lround(look.crop[0] * upright.width())), y0 = int(std::lround(look.crop[1] * upright.height()));
    const int x1 = int(std::lround(look.crop[2] * upright.width())), y1 = int(std::lround(look.crop[3] * upright.height()));
    return upright.copy(QRect(x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)).intersected(upright.rect()));
}

}  // namespace bb
