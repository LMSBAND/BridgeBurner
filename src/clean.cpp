#include "clean.h"
#include "config.h"
#include "faces.h"
#include "faces_model.h"

#include "images.h"
#include "sharpen.h"

#include <QDataStream>

#include <QDateTime>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QVector>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <numeric>
#include <random>
#include <thread>

namespace bb {

namespace {

// Where the time goes. With BB_CLEAN_TIMES set, each stage of a cleaning says
// (on standard error) how long it took: for finding out, not for anybody's use.
struct Clock {
    QElapsedTimer t;
    const bool on = qEnvironmentVariableIsSet("BB_CLEAN_TIMES");
    Clock() { t.start(); }
    void took(const char *what)
    {
        if (on)
            std::fprintf(stderr, "  %-46s %7.2f s\n", what, t.restart() / 1000.0);
    }
};

// Four numbers worked on at once, as every processor Bridge Burner is built for can.
typedef float Four __attribute__((vector_size(16)));
inline Four fourAt(const float *p)
{
    Four v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
inline float summed(Four v)
{
    return (v[0] + v[1]) + (v[2] + v[3]);
}
// The squared differences of n numbers (a multiple of four), summed.
inline float apartOf(const float *a, const float *b, int n)
{
    Four sum = {0, 0, 0, 0};
    for (int i = 0; i < n; i += 4) {
        const Four d = fourAt(a + i) - fourAt(b + i);
        sum += d * d;
    }
    return summed(sum);
}

// Where red, the first green, the second green and blue sit in the pattern's 2x2.
struct Sites {
    int y[4] = {}, x[4] = {};
    bool ok = false;
};

Sites sitesOf(const RawFrame &f)
{
    Sites s;
    int greens = 0, reds = 0, blues = 0;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            const int colour = f.colour[y][x];
            const int which = colour == 0 ? 0 : colour == 2 ? 3 : 1 + greens;
            if (colour == 1)
                ++greens;
            reds += colour == 0;
            blues += colour == 2;
            if (which > 3)
                return s;
            s.y[which] = y;
            s.x[which] = x;
        }
    }
    s.ok = reds == 1 && blues == 1 && greens == 2;
    return s;
}

double quantileOfSorted(const std::vector<double> &sorted, double q)       // (as numpy's)
{
    const double at = q * double(sorted.size() - 1);
    const size_t lo = size_t(at), hi = std::min(lo + 1, sorted.size() - 1);
    return sorted[lo] + (at - double(lo)) * (sorted[hi] - sorted[lo]);
}

inline int mirroredOnce(int i, int n)       // (d c b | a b c d | c b a)
{
    if (n == 1)
        return 0;
    while (i < 0 || i >= n)
        i = i < 0 ? -i : 2 * (n - 1) - i;
    return i;
}

}  // namespace

// ---- a frame as numbers -----------------------------------------------------------------

Grid mosaicOf(const RawFrame &f)
{
    Grid m(f.width, f.height);
    shareOut(f.height, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            float *dst = m.row(y);
            const quint16 *src = f.mosaic.constData() + size_t(y) * f.width;
            for (int x = 0; x < f.width; ++x)
                dst[x] = float(src[x]) - f.black[y & 1][x & 1];
        }
    });
    return m;
}

Planes planesOf(const Grid &mosaic, const RawFrame &f)
{
    Planes planes;
    const Sites s = sitesOf(f);
    if (!s.ok)
        return planes;
    const int w = mosaic.w / 2, h = mosaic.h / 2;
    for (int k = 0; k < 4; ++k) {
        planes.p[k] = Grid(w, h);
        for (int y = 0; y < h; ++y) {
            const float *src = mosaic.row(2 * y + s.y[k]) + s.x[k];
            float *dst = planes.p[k].row(y);
            for (int x = 0; x < w; ++x)
                dst[x] = src[2 * x];
        }
    }
    return planes;
}

void weave(const Planes &planes, const RawFrame &f, Grid &mosaic)
{
    const Sites s = sitesOf(f);
    for (int k = 0; k < 4; ++k) {
        const Grid &p = planes.p[k];
        for (int y = 0; y < p.h; ++y) {
            float *dst = mosaic.row(2 * y + s.y[k]) + s.x[k];
            const float *src = p.row(y);
            for (int x = 0; x < p.w; ++x)
                dst[2 * x] = src[x];
        }
    }
}

float whiteOf(const RawFrame &f)
{
    return f.white - (f.black[0][0] + f.black[0][1] + f.black[1][0] + f.black[1][1]) / 4;
}

// ---- how wrong a reading can be -----------------------------------------------------------

NoiseModel measureNoise(const Planes &planes, float white)
{
    // The greens are cut into blocks, each block's variance taken (of G1 - G2,
    // which is twice a photosite's), and of the blocks of one brightness the
    // calm ones believed: texture only ever adds. The calm ones are the fifth
    // from the bottom, and what the fifth from the bottom of such variances is
    // of the true one is known (chi-squared, 64 readings): 0.849.
    const int block = 8, fewest = 60;
    const double calm = 0.2, calmIsOfTrue = 0.8490077815613868;
    const Grid &g1 = planes.p[1], &g2 = planes.p[2];
    const int bw = g1.w / block, bh = g1.h / block;
    if (bw * bh < fewest * 4)
        return {};
    struct Block { double mean, var; };
    std::vector<Block> blocks;
    blocks.reserve(size_t(bw) * bh);
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            double sum = 0, squares = 0;
            float peak = -1e30f;
            for (int y = by * block; y < (by + 1) * block; ++y) {
                const float *a = g1.row(y) + bx * block, *b = g2.row(y) + bx * block;
                for (int x = 0; x < block; ++x) {
                    const float level = (a[x] + b[x]) / 2, d = a[x] - b[x];
                    sum += level;
                    squares += double(d * d);
                    peak = std::max(peak, level);
                }
            }
            if (peak < white * 0.85f)       // nothing in it near full
                blocks.push_back({sum / (block * block), squares / (block * block) / 2.0});
        }
    }
    if (blocks.size() < size_t(fewest * 4))
        return {};
    const int bins = int(std::min<size_t>(40, blocks.size() / 100));       // (40 for anything a camera makes; fewer for a small frame)
    std::sort(blocks.begin(), blocks.end(), [](const Block &a, const Block &b) { return a.mean < b.mean; });
    std::vector<double> means(blocks.size());
    for (size_t i = 0; i < blocks.size(); ++i)
        means[i] = blocks[i].mean;
    std::vector<double> edges;
    for (int i = 0; i <= bins; ++i) {
        const double e = quantileOfSorted(means, double(i) / bins);
        if (edges.empty() || e > edges.back())
            edges.push_back(e);
    }
    std::vector<double> xs, vs;
    for (size_t i = 0; i + 1 < edges.size(); ++i) {
        const size_t from = size_t(std::lower_bound(means.begin(), means.end(), edges[i]) - means.begin());
        const size_t to = size_t(std::lower_bound(means.begin(), means.end(), edges[i + 1]) - means.begin());
        if (to - from < size_t(fewest))
            continue;
        std::vector<double> vars;
        double sum = 0;
        for (size_t k = from; k < to; ++k) {
            vars.push_back(blocks[k].var);
            sum += blocks[k].mean;
        }
        std::sort(vars.begin(), vars.end());
        xs.push_back(sum / double(to - from));
        vs.push_back(quantileOfSorted(vars, calm) / calmIsOfTrue);
    }
    if (xs.size() < 4)
        return {};

    // variance = a x + b with neither below nothing; three times, the later ones without the wild bins.
    std::vector<bool> keep(xs.size(), true);
    double a = 0, b = 0;
    for (int round = 0; round < 3; ++round) {
        double sxx = 0, sx = 0, s1 = 0, sxv = 0, sv = 0;
        for (size_t i = 0; i < xs.size(); ++i) {
            if (!keep[i])
                continue;
            const double w = 1.0 / std::max(vs[i], 1e-6), ww = w * w;     // a variance is known to a share of itself
            sxx += ww * xs[i] * xs[i];
            sx += ww * xs[i];
            s1 += ww;
            sxv += ww * xs[i] * vs[i];
            sv += ww * vs[i];
        }
        const double det = sxx * s1 - sx * sx;
        if (det != 0) {
            a = (sxv * s1 - sx * sv) / det;
            b = (sxx * sv - sx * sxv) / det;
        }
        if (det == 0 || b < 0) {           // no read noise below none: through the origin
            a = sxx > 0 ? sxv / sxx : 0;
            b = 0;
        }
        size_t kept = 0;
        for (size_t i = 0; i < xs.size(); ++i) {
            const double fit = std::max(a * xs[i] + b, 1e-6);
            keep[i] = std::fabs((vs[i] - (a * xs[i] + b)) / fit) < 0.35;
            kept += keep[i];
        }
        if (kept < 4)
            std::fill(keep.begin(), keep.end(), true);
    }
    NoiseModel model;
    if (std::isfinite(a) && std::isfinite(b) && a > 0) {
        model.a = a;
        model.b = b;
    }
    return model;
}

// The generalised Anscombe transform: after it the noise has variance 1 at every brightness.
Planes stabilised(const Planes &planes, const NoiseModel &n)
{
    Planes out;
    const float a = float(n.a), b = float(n.b);
    for (int k = 0; k < 4; ++k) {
        out.p[k] = Grid(planes.p[k].w, planes.p[k].h);
        const std::vector<float> &src = planes.p[k].v;
        std::vector<float> &dst = out.p[k].v;
        for (size_t i = 0; i < src.size(); ++i)
            dst[i] = (2.0f / a) * std::sqrt(std::max(a * src[i] + 0.375f * a * a + b, 0.0f));
    }
    return out;
}

// And back (the closed-form unbiased inverse, Makitalo and Foi's). Its correction is
// for readings that were averaged; it is nothing at y = 2 sqrt(3/8) and runs away below
// that, where only a reading far under black can be (a dead photosite). There the
// transform is simply undone.
Planes unstabilised(const Planes &planes, const NoiseModel &n)
{
    Planes out;
    const double a = n.a, readNoise = n.b / (n.a * n.a), root = std::sqrt(1.5), join = 2 * std::sqrt(0.375);
    for (int k = 0; k < 4; ++k) {
        out.p[k] = Grid(planes.p[k].w, planes.p[k].h);
        const std::vector<float> &src = planes.p[k].v;
        std::vector<float> &dst = out.p[k].v;
        for (size_t i = 0; i < src.size(); ++i) {
            const double y = std::max(double(src[i]), 0.0);
            const double e = y < join ? 0.25 * y * y - 0.375
                                      : 0.25 * y * y + 0.25 * root / y - 1.375 / (y * y) + 0.625 * root / (y * y * y) - 0.125;
            dst[i] = float(a * (e - readNoise));
        }
    }
    return out;
}

// ---- the cleaning ---------------------------------------------------------------------------

namespace {

// Two places are the same surface if, over the readings compared, their squared
// differences halved come to the count of readings, give or take: that is
// chi-squared's mean, and `agree` of its standard deviations over is allowed.
double mostFor(double readings, double agree)
{
    return 2.0 * (readings + agree * std::sqrt(2.0 * readings));
}

std::vector<float> mirroredOut(const Grid &g, int pad)      // with its edges mirrored outwards, so that no place is short of neighbours
{
    const int pw = g.w + 2 * pad;
    std::vector<float> out(size_t(pw) * size_t(g.h + 2 * pad));
    for (int y = -pad; y < g.h + pad; ++y) {
        const float *src = g.row(mirroredOnce(y, g.h));
        float *dst = out.data() + size_t(y + pad) * pw;
        for (int x = -pad; x < g.w + pad; ++x)
            dst[x + pad] = src[mirroredOnce(x, g.w)];
    }
    return out;
}

void onEveryCore(const std::function<void()> &work)
{
    const int threads = std::max(1, int(std::thread::hardware_concurrency()));
    std::vector<std::thread> others;
    for (int i = 1; i < threads; ++i)
        others.emplace_back(work);
    work();
    for (std::thread &t : others)
        t.join();
}

// The squares: for each place, every place near it whose little square (in all four
// colours at once) is the same as its own stands in for it. E: each place's mean of
// those; den: how many there were, itself among them.
void squares(const Planes &Y, int search, int patch, double agree, Planes &E, Grid &den)
{
    const int K = 4, w = Y.p[0].w, h = Y.p[0].h, P = patch;
    const int pad = search + patch + 1, pw = w + 2 * pad;
    std::vector<float> padded[K];
    for (int k = 0; k < K; ++k)
        padded[k] = mirroredOut(Y.p[k], pad);
    const double most = mostFor(K * double(2 * P + 1) * (2 * P + 1), agree);
    for (int k = 0; k < K; ++k)
        E.p[k] = Grid(w, h);
    den = Grid(w, h);

    // A tile at a time, small enough to stay in a core's own memory; a core takes the next when it is done.
    const int tile = 64, across = (w + tile - 1) / tile, down = (h + tile - 1) / tile;
    std::atomic<int> next(0);
    onEveryCore([&] {
        const int span = tile + 2 * P;
        std::vector<double> e(size_t(span) * span), along(size_t(span) * tile), num(size_t(K) * tile * tile), count(size_t(tile) * tile);
        for (;;) {
            const int t = next.fetch_add(1);
            if (t >= across * down)
                return;
            const int y0 = (t / across) * tile, x0 = (t % across) * tile;
            const int th = std::min(tile, h - y0), tw = std::min(tile, w - x0);
            // every place stands in for itself
            for (int k = 0; k < K; ++k) {
                for (int y = 0; y < th; ++y) {
                    for (int x = 0; x < tw; ++x)
                        num[(size_t(k) * tile + y) * tile + x] = Y.p[k].at(y0 + y, x0 + x);
                }
            }
            std::fill(count.begin(), count.end(), 1.0);
            for (int dy = -search; dy <= search; ++dy) {
                for (int dx = -search; dx <= search; ++dx) {
                    if (dy == 0 && dx == 0)
                        continue;
                    // each photosite's squared difference from the one (dy, dx) away, the four colours together
                    std::fill(e.begin(), e.begin() + size_t(th + 2 * P) * span, 0.0);
                    for (int k = 0; k < K; ++k) {
                        for (int yy = 0; yy < th + 2 * P; ++yy) {
                            const float *here = padded[k].data() + size_t(y0 - P + yy + pad) * pw + (x0 - P + pad);
                            const float *there = here + dy * pw + dx;
                            double *row = e.data() + size_t(yy) * span;
                            for (int xx = 0; xx < tw + 2 * P; ++xx) {
                                const float d = here[xx] - there[xx];
                                row[xx] += double(d * d);
                            }
                        }
                    }
                    // summed over the square: along, then down
                    for (int yy = 0; yy < th + 2 * P; ++yy) {
                        const double *row = e.data() + size_t(yy) * span;
                        double *sum = along.data() + size_t(yy) * tile;
                        for (int x = 0; x < tw; ++x) {
                            double s = 0;
                            for (int i = 0; i <= 2 * P; ++i)
                                s += row[x + i];
                            sum[x] = s;
                        }
                    }
                    for (int y = 0; y < th; ++y) {
                        for (int x = 0; x < tw; ++x) {
                            double s = 0;
                            for (int i = 0; i <= 2 * P; ++i)
                                s += along[size_t(y + i) * tile + x];
                            if (s > most)
                                continue;
                            const size_t there = size_t(y0 + y + pad + dy) * pw + size_t(x0 + x + pad + dx);
                            for (int k = 0; k < K; ++k)
                                num[(size_t(k) * tile + y) * tile + x] += padded[k][there];
                            count[size_t(y) * tile + x] += 1.0;
                        }
                    }
                }
            }
            for (int y = 0; y < th; ++y) {
                for (int x = 0; x < tw; ++x) {
                    const double n = count[size_t(y) * tile + x];
                    for (int k = 0; k < K; ++k)
                        E.p[k].at(y0 + y, x0 + x) = float(num[(size_t(k) * tile + y) * tile + x] / n);
                    den.at(y0 + y, x0 + x) = float(n);
                }
            }
        }
    });
}

// Turned and mirrored. The squares only ever ask whether a square is the same as
// another shifted; along a curved line or a hair none is. Where they found fewer
// than `below`, each candidate is asked again the seven other ways a square can lie.
// A turn or a mirroring about a red photosite lays the Bayer pattern on itself (red
// on red, blue on blue, green on green, the two greens changing places when the axes
// do), so a turned square is compared photosite for photosite on the mosaic, each
// with one of its own colour.
void turned(const Planes &Y, const Sites &sites, int search, double agree, double below, Planes &E, Grid &den)
{
    const int K = 4, w = Y.p[0].w, h = Y.p[0].h;
    // the stabilised readings as the mosaic they came from
    Grid mosaic(2 * w, 2 * h);
    for (int k = 0; k < K; ++k) {
        for (int y = 0; y < h; ++y) {
            float *dst = mosaic.row(2 * y + sites.y[k]) + sites.x[k];
            const float *src = Y.p[k].row(y);
            for (int x = 0; x < w; ++x)
                dst[2 * x] = src[x];
        }
    }
    const int pad = 2 * search + 6, pw = mosaic.w + 2 * pad;
    const std::vector<float> M = mirroredOut(mosaic, pad);
    const double most = mostFor(K * 9.0, agree);
    // the ways a square can lie, the first (as it is) left out: (row, column) -> (a row + b column, c row + d column)
    static const int poses[7][4] = {{0, -1, 1, 0}, {-1, 0, 0, -1}, {0, 1, -1, 0}, {1, 0, 0, -1}, {-1, 0, 0, 1}, {0, 1, 1, 0}, {0, -1, -1, 0}};
    const int ry = sites.y[0], rx = sites.x[0];         // red's place in the 2x2: what is turned about
    // Where each of the square's six by six photosites is from its red one, as it is and each
    // way it can lie; and where the place's own four are. Worked out once.
    ptrdiff_t own[36], lying[7][36], four[7][K];
    for (int oy = -2 - ry, i = 0; oy <= 3 - ry; ++oy) {
        for (int ox = -2 - rx; ox <= 3 - rx; ++ox, ++i) {
            own[i] = ptrdiff_t(oy) * pw + ox;
            for (int g = 0; g < 7; ++g)
                lying[g][i] = ptrdiff_t(poses[g][0] * oy + poses[g][1] * ox) * pw + (poses[g][2] * oy + poses[g][3] * ox);
        }
    }
    for (int g = 0; g < 7; ++g) {
        for (int k = 0; k < K; ++k) {
            const int oy = sites.y[k] - ry, ox = sites.x[k] - rx;
            four[g][k] = ptrdiff_t(poses[g][0] * oy + poses[g][1] * ox) * pw + (poses[g][2] * oy + poses[g][3] * ox);
        }
    }
    // What can be said of a square without comparing it, as in the squares above: for each
    // colour's nine readings in the three by three cells about every cell of the mosaic,
    // their level, their tilt across and down, and their spread about that; the four colours
    // of a cell side by side. A square lying any way holds nine of each colour, in three by
    // three cells (about the square's own cell, or the one beside it), and each of this
    // square's colours is compared with one of them: its own, or for a green the other green
    // when the square lies turned a quarter. And a square that lies turned or mirrored has
    // its tilts turned or mirrored with it: so the way a candidate would have to lie is
    // mostly settled by which way it tilts, before any of it is compared.
    const int cw = pw / 2, ch = (mosaic.h + 2 * pad) / 2, F = 4 * K;
    std::vector<float> known(size_t(cw) * ch * F, 0.0f);
    shareOut(ch - 2, [&](int from, int to) {
        for (int cy = from + 1; cy < to + 1; ++cy) {
            for (int cx = 1; cx < cw - 1; ++cx) {
                float *t = known.data() + (size_t(cy) * cw + size_t(cx)) * F;
                for (int k = 0; k < K; ++k) {
                    float sum = 0, squares = 0, across = 0, down = 0;
                    for (int j = -1; j <= 1; ++j) {
                        const float *row = M.data() + size_t(2 * (cy + j) + sites.y[k]) * pw + size_t(2 * cx + sites.x[k]);
                        const float three = row[-2] + row[0] + row[2];
                        sum += three;
                        squares += row[-2] * row[-2] + row[0] * row[0] + row[2] * row[2];
                        across += row[2] - row[-2];
                        down += float(j) * three;
                    }
                    const float level = sum * (1.0f / 3.0f), tx = across * 0.40824829f, ty = down * 0.40824829f;
                    t[k] = level;
                    t[K + k] = tx;
                    t[2 * K + k] = ty;
                    t[3 * K + k] = std::sqrt(std::max(squares - level * level - tx * tx - ty * ty, 0.0f));
                }
            }
        }
    });
    // And a first, rough look, which is what lets most candidates go: the four colours'
    // levels added up, and their tilts added up. A candidate whose level is far from this
    // square's is not it, whichever way it lies; and it can only lie the ways that bring its
    // tilt round to this square's. (Rough, because a square lying another way takes its
    // colours from a cell to one side: so what is allowed for is generous, some four times
    // what the noise alone would make the difference.)
    std::vector<float> rough(size_t(cw) * ch * 3, 0.0f);
    shareOut(ch, [&](int from, int to) {
        for (size_t i = size_t(from) * cw, end = size_t(to) * cw; i < end; ++i) {
            const float *t = known.data() + i * F;
            rough[3 * i] = t[0] + t[1] + t[2] + t[3];
            rough[3 * i + 1] = t[K] + t[K + 1] + t[K + 2] + t[K + 3];
            rough[3 * i + 2] = t[2 * K] + t[2 * K + 1] + t[2 * K + 2] + t[2 * K + 3];
        }
    });
    const float levelFar = 8.0f * 16.0f, tiltFar = 8.0f * 18.4f;
    // Along one way of the square as it lies (its six offsets from the red photosite start at
    // `lowest`), which cell the middle one of a colour's three is in, from the square's own:
    // the colour is at offsets of the same evenness as (its place in the 2x2 - red's).
    const auto middleCell = [](int lowest, int red, int site) {
        int first = lowest;
        while (((red + first - site) % 2 + 2) % 2 != 0)
            ++first;
        return (red + first - site) / 2 + 1;
    };
    // For each way of lying and each of this square's colours: where the candidate's numbers
    // for the colour it is compared with are (from the candidate's own cell's), and how its
    // tilts read in this square's own rows and columns (which of the two, and with which sign).
    struct Theirs {
        ptrdiff_t level, spread, acrossFrom, downFrom;
        float acrossSign, downSign;
    };
    Theirs theirs[7][K];
    for (int g = 0; g < 7; ++g) {
        // the rows the lying square takes up are its own rows or columns, as they are or turned about; the columns likewise
        const int a = poses[g][0], b = poses[g][1], c = poses[g][2], d = poses[g][3];
        const int ownRows[2] = {-2 - ry, 3 - ry}, ownCols[2] = {-2 - rx, 3 - rx};
        const int rowLowest = a != 0 ? (a > 0 ? ownRows[0] : -ownRows[1]) : (b > 0 ? ownCols[0] : -ownCols[1]);
        const int colLowest = d != 0 ? (d > 0 ? ownCols[0] : -ownCols[1]) : (c > 0 ? ownRows[0] : -ownRows[1]);
        for (int k = 0; k < K; ++k) {
            const int with = a == 0 && (k == 1 || k == 2) ? 3 - k : k;      // (turned a quarter, the greens change places)
            const ptrdiff_t cell = (ptrdiff_t(middleCell(rowLowest, ry, sites.y[with])) * cw + middleCell(colLowest, rx, sites.x[with])) * F;
            Theirs &t = theirs[g][k];
            t.level = cell + with;
            t.spread = cell + 3 * K + with;
            // this square's tilt across is the candidate's d times its tilt across and b times its tilt down; its tilt
            // down is c times the candidate's across and a times its down (one of each pair is nothing)
            t.acrossFrom = cell + (d != 0 ? K : 2 * K) + with;
            t.acrossSign = float(d != 0 ? d : b);
            t.downFrom = cell + (a != 0 ? 2 * K : K) + with;
            t.downSign = float(a != 0 ? a : c);
        }
    }
    const float farApart = float(most) * 1.002f + 0.05f;
    shareOut(h, [&](int from, int to) {
        for (int py = from; py < to; ++py) {
            for (int px = 0; px < w; ++px) {
                const float had = den.at(py, px);
                if (had >= below)
                    continue;
                const int Py = 2 * py + ry + pad, Px = 2 * px + rx + pad;
                const float *P = M.data() + size_t(Py) * pw + Px;
                float mine[36];
                for (int i = 0; i < 36; ++i)
                    mine[i] = P[own[i]];
                // (this square as it is: three by three cells about its own, every colour)
                const float *T = known.data() + (size_t(Py / 2) * cw + size_t(Px / 2)) * F;
                double total[K] = {};
                int count = 0;
                const float *R = rough.data() + (size_t(Py / 2) * cw + size_t(Px / 2)) * 3;
                for (int dy = -search; dy <= search; ++dy) {
                    for (int dx = -search; dx <= search; ++dx) {
                        if (dy == 0 && dx == 0)
                            continue;
                        const ptrdiff_t cell = ptrdiff_t(dy) * cw + dx;
                        const float *RQ = R + cell * 3;
                        const float dLevelAll = R[0] - RQ[0];
                        if (dLevelAll * dLevelAll > levelFar)
                            continue;
                        const float *TQ = T + cell * F;
                        const float *Q = P + ptrdiff_t(2 * dy) * pw + 2 * dx;
                        for (int g = 0; g < 7; ++g) {
                            // its tilt, lying this way, against this square's
                            const float across = float(poses[g][3]) * RQ[1] + float(poses[g][1]) * RQ[2], down = float(poses[g][2]) * RQ[1] + float(poses[g][0]) * RQ[2];
                            if ((R[1] - across) * (R[1] - across) + (R[2] - down) * (R[2] - down) > tiltFar)
                                continue;
                            const ptrdiff_t *lies = lying[g];
                            const Theirs *with = theirs[g];
                            float apart = 0;
                            for (int k = 0; k < K; ++k) {
                                const Theirs &t = with[k];
                                const float dLevel = T[k] - TQ[t.level], dSpread = T[3 * K + k] - TQ[t.spread];
                                const float dAcross = T[K + k] - t.acrossSign * TQ[t.acrossFrom], dDown = T[2 * K + k] - t.downSign * TQ[t.downFrom];
                                apart += dLevel * dLevel + dSpread * dSpread + dAcross * dAcross + dDown * dDown;
                            }
                            if (apart > farApart)
                                continue;
                            double s = 0;
                            bool same = true;
                            // a row of the square at a time: let go at the first that takes it too far
                            for (int row = 0; row < 6 && same; ++row) {
                                for (int i = 6 * row; i < 6 * row + 6; ++i) {
                                    const float diff = mine[i] - Q[lies[i]];
                                    s += double(diff * diff);
                                }
                                same = s <= most;
                            }
                            if (!same)
                                continue;
                            for (int k = 0; k < K; ++k)
                                total[k] += Q[four[g][k]];
                            ++count;
                        }
                    }
                }
                if (count == 0)
                    continue;
                for (int k = 0; k < K; ++k)
                    E.p[k].at(py, px) = float((double(E.p[k].at(py, px)) * had + total[k]) / (double(had) + count));
                den.at(py, px) = had + float(count);
            }
        }
    });
}

// Walked. A square laid on an edge has both sides in it; a walker starting at a
// place and stepping to its neighbours stays on its own side. It walks over what
// has been made of the picture so far (far less noisy than the readings: a faint
// edge shows in it) and goes by two things at each step, in each colour:
//   the step itself: how far this place's light is from the starting place's, in
//     units of how far off the two can be. All four colours far off at once is a
//     wall, and not stepped on.
//   the tally: noise wobbles both ways and cancels along a path; a real drift,
//     towards dark or towards light, keeps going one way and adds up. Two tallies
//     a colour, one each way, each taking in the step less an allowance and never
//     falling below nothing. A path whose tally is up is not believed; one whose
//     tally is high is ended.
// The readings of every place reached by a believed path stand in too.
void walked(const Planes &Y, int search, Planes &E, Grid &den, float enough = 0)
{
    const int K = 4, w = Y.p[0].w, h = Y.p[0].h, S = search, side = 2 * S + 1;
    const float allowance = 0.5f, believed = 1.5f, ended = 4.0f;
    const double wall = 13.3;       // (of four colours' steps squared and summed: one time in a hundred by chance)
    const int pad = S + 1, pw = w + 2 * pad;
    std::vector<float> Yp[K], Gp[K];
    for (int k = 0; k < K; ++k) {
        Yp[k] = mirroredOut(Y.p[k], pad);
        Gp[k] = mirroredOut(E.p[k], pad);
    }
    Grid variance(w, h);            // how far off each place of what is walked over can be
    for (size_t i = 0; i < variance.v.size(); ++i)
        variance.v[i] = 1.0f / den.v[i];
    const std::vector<float> Vp = mirroredOut(variance, pad);
    Planes out;
    for (int k = 0; k < K; ++k)
        out.p[k] = Grid(w, h);
    Grid counted(w, h);
    shareOut(h, [&](int from, int to) {
        std::vector<float> tally(size_t(side) * side * 2 * K);
        std::vector<signed char> state(size_t(side) * side);       // 0 not come to, 1 walked on, 2 wall
        std::vector<int> queue(size_t(side) * side);
        for (int py = from; py < to; ++py) {
            for (int px = 0; px < w; ++px) {
                if (enough > 0 && den.at(py, px) >= enough) {       // (it has enough standing in for it already)
                    for (int k = 0; k < K; ++k)
                        out.p[k].at(py, px) = E.p[k].at(py, px);
                    counted.at(py, px) = den.at(py, px);
                    continue;
                }
                std::fill(state.begin(), state.end(), 0);
                const int start = S * side + S;
                state[size_t(start)] = 1;
                std::fill(tally.begin() + size_t(start) * 2 * K, tally.begin() + size_t(start + 1) * 2 * K, 0.0f);
                queue[0] = start;
                int head = 0, tail = 1, count = 0;
                const float had = den.at(py, px), vref = 1.0f / had;
                float mine[K];
                for (int k = 0; k < K; ++k)
                    mine[k] = E.p[k].at(py, px);
                double total[K] = {};
                while (head < tail) {
                    const int u = queue[size_t(head++)], uy = u / side, ux = u % side;
                    const float *tu = tally.data() + size_t(u) * 2 * K;
                    float up = 0;
                    for (int j = 0; j < 2 * K; ++j)
                        up = std::max(up, tu[j]);
                    for (int ddy = -1; ddy <= 1; ++ddy) {
                        for (int ddx = -1; ddx <= 1; ++ddx) {
                            const int vy = uy + ddy, vx = ux + ddx;
                            if (vy < 0 || vy >= side || vx < 0 || vx >= side || state[size_t(vy * side + vx)] != 0)
                                continue;
                            const int v = vy * side + vx;
                            const size_t at = size_t(py + vy - S + pad) * pw + size_t(px + vx - S + pad);
                            const float scale = 1.0f / std::sqrt(Vp[at] + vref);
                            float dev[K];
                            double chi = 0;
                            for (int k = 0; k < K; ++k) {
                                dev[k] = (Gp[k][at] - mine[k]) * scale;
                                chi += double(dev[k] * dev[k]);
                            }
                            if (chi > wall) {
                                state[size_t(v)] = 2;
                                continue;
                            }
                            float *tv = tally.data() + size_t(v) * 2 * K;
                            float worst = 0;
                            for (int k = 0; k < K; ++k) {
                                tv[2 * k] = std::max(0.0f, tu[2 * k] + dev[k] - allowance);            // towards light
                                tv[2 * k + 1] = std::max(0.0f, tu[2 * k + 1] - dev[k] - allowance);    // towards dark
                                worst = std::max(worst, std::max(tv[2 * k], tv[2 * k + 1]));
                            }
                            if (worst > ended) {
                                state[size_t(v)] = 2;
                                continue;
                            }
                            state[size_t(v)] = 1;
                            queue[size_t(tail++)] = v;
                            if (up <= believed) {
                                for (int k = 0; k < K; ++k)
                                    total[k] += Yp[k][at];
                                ++count;
                            }
                        }
                    }
                }
                for (int k = 0; k < K; ++k)
                    out.p[k].at(py, px) = float((double(mine[k]) * had + total[k]) / (double(had) + count));
                counted.at(py, px) = had + float(count);
            }
        }
    });
    E = std::move(out);
    den = std::move(counted);
}

// The squares, for the places that are short of stand-ins only (den below `enough`), a place
// at a time: each candidate's square is compared row by row, and let go at the first row that
// takes the difference past what the same surface could show. What stood in for the place
// already (den of them, making E) is kept and added to.
void squaresWhereShort(const Planes &Y, int search, double agree, float enough, Planes &E, Grid &den, int plenty)
{
    const int K = 4, w = Y.p[0].w, h = Y.p[0].h;
    const int pad = search + 2, pw = w + 2 * pad;
    // the four colours of a place side by side: a square is then three short runs of memory
    std::vector<float> all(size_t(pw) * size_t(h + 2 * pad) * K);
    for (int k = 0; k < K; ++k) {
        const std::vector<float> padded = mirroredOut(Y.p[k], pad);
        for (size_t i = 0; i < padded.size(); ++i)
            all[i * K + size_t(k)] = padded[i];
    }
    const float most = float(mostFor(K * 9.0, agree));
    // What can be said of a square without comparing it, a colour at a time: the level of its
    // nine readings, how they tilt across and down, and how far they are spread about that
    // (the root of what is left of their squares when level and tilt are taken off). Those are
    // the readings measured along four directions at right angles, so two squares cannot be
    // nearer each other than the four say: the squared differences of the readings come to at
    // least the squared differences of these. Most candidates are let go on sixteen numbers,
    // and none that would have stood in is.
    const int ph = h + 2 * pad;
    const int F = 4 * K;                                // a place's levels, tilts across, tilts down, spreads
    std::vector<float> known(size_t(pw) * ph * F, 0.0f);
    shareOut(ph - 2, [&](int from, int to) {
        for (int y = from + 1; y < to + 1; ++y) {
            for (int x = 1; x < pw - 1; ++x) {
                float sum[K] = {}, squares[K] = {}, across[K] = {}, down[K] = {};
                for (int oy = -1; oy <= 1; ++oy) {
                    const float *a = all.data() + (size_t(y + oy) * pw + size_t(x - 1)) * K;
                    for (int k = 0; k < K; ++k) {
                        const float row = a[k] + a[K + k] + a[2 * K + k];
                        sum[k] += row;
                        squares[k] += a[k] * a[k] + a[K + k] * a[K + k] + a[2 * K + k] * a[2 * K + k];
                        across[k] += a[2 * K + k] - a[k];
                        down[k] += float(oy) * row;
                    }
                }
                float *t = known.data() + (size_t(y) * pw + size_t(x)) * F;
                for (int k = 0; k < K; ++k) {
                    const float level = sum[k] * (1.0f / 3.0f), tx = across[k] * 0.40824829f, ty = down[k] * 0.40824829f;      // (1 / sqrt 6)
                    t[k] = level;
                    t[K + k] = tx;
                    t[2 * K + k] = ty;
                    t[3 * K + k] = std::sqrt(std::max(squares[k] - level * level - tx * tx - ty * ty, 0.0f));
                }
            }
        }
    });
    const float farApart = most * 1.002f + 0.05f;       // (a little over: what is known of a square is rounded)
    // The candidates, the nearest first: when plenty have stood in, the rest are not asked.
    // (The nearest are the likeliest to be the same surface, and past plenty there is little
    // noise left to take off.)
    std::vector<std::pair<int, ptrdiff_t>> byDistance;
    for (int dy = -search; dy <= search; ++dy) {
        for (int dx = -search; dx <= search; ++dx) {
            if (dy != 0 || dx != 0)
                byDistance.push_back({dy * dy + dx * dx, ptrdiff_t(dy) * pw + dx});
        }
    }
    std::stable_sort(byDistance.begin(), byDistance.end(), [](const std::pair<int, ptrdiff_t> &a, const std::pair<int, ptrdiff_t> &b) { return a.first < b.first; });
    std::vector<ptrdiff_t> candidates;
    for (const auto &c : byDistance)
        candidates.push_back(c.second);
    const int stopAt = plenty > 0 ? plenty : int(candidates.size()) + 1;
    shareOut(h, [&](int from, int to) {
        for (int py = from; py < to; ++py) {
            for (int px = 0; px < w; ++px) {
                const float had = den.at(py, px);
                if (had >= enough)
                    continue;
                const size_t at = (size_t(py + pad) * pw + size_t(px + pad)) * K;
                const float *here = all.data() + at;
                const float *mine = known.data() + (at / K) * F;
                double total[K] = {};
                int count = 0;
                for (const ptrdiff_t candidate : candidates) {
                    const float *theirs = mine + candidate * F;
                    if (apartOf(mine, theirs, F) > farApart)
                        continue;
                    const float *there = here + candidate * K;
                    float sum = 0;
                    bool same = true;
                    for (int oy = -1; oy <= 1 && same; ++oy) {
                        sum += apartOf(here + (ptrdiff_t(oy) * pw - 1) * K, there + (ptrdiff_t(oy) * pw - 1) * K, 3 * K);
                        same = sum <= most;
                    }
                    if (!same)
                        continue;
                    for (int k = 0; k < K; ++k)
                        total[k] += there[k];
                    if (++count >= stopAt)
                        break;
                }
                if (count == 0)
                    continue;
                for (int k = 0; k < K; ++k)
                    E.p[k].at(py, px) = float((double(E.p[k].at(py, px)) * had + total[k]) / (double(had) + count));
                den.at(py, px) = had + float(count);
            }
        }
    });
}

}  // namespace

// The surfaces first (surfaces.cpp), which is most of a picture and costs little; then, only
// where they left a place short, the look-alikes, as columns() finds them.
Planes columnsQuick(const Planes &Y, const RawFrame &frame, Grid *standIns, float enough, int search, double agree, int lattices, double turnedBelow,
                    double surfacesAgree, int plenty, double ease, const Grid *easeGiven, Grid *easeMade)
{
    Clock clock;
    Grid den;
    // (the smallest squares are only heard: surfaces.cpp says why)
    Grid detail;
    Planes E = surfaces(Y, &den, lattices, surfacesAgree, 6.0, nullptr, 1, ease > 0 && !easeGiven ? &detail : nullptr);
    clock.took("    surfaces (noise on an even plane)");
    const int w = den.w, h = den.h;
    // How far each place is from one the surfaces left short (0: it is one), up to `seam`
    // places. The look-alikes are found for the short places and for those within that of
    // them, and there the two answers are run into each other: so that where the one way of
    // cleaning gives over to the other, nothing shows.
    const int seam = 4;
    std::vector<unsigned char> far(den.v.size());
    for (size_t i = 0; i < den.v.size(); ++i)
        far[i] = den.v[i] < enough ? 0 : static_cast<unsigned char>(seam + 1);
    for (int y = 0; y < h; ++y) {               // (down and across, then back: the nearest by steps along rows and columns)
        unsigned char *row = far.data() + size_t(y) * w;
        for (int x = 0; x < w; ++x) {
            int d = row[x];
            if (x > 0)
                d = std::min(d, row[x - 1] + 1);
            if (y > 0)
                d = std::min(d, row[x - w] + 1);
            row[x] = static_cast<unsigned char>(d);
        }
    }
    for (int y = h - 1; y >= 0; --y) {
        unsigned char *row = far.data() + size_t(y) * w;
        for (int x = w - 1; x >= 0; --x) {
            int d = row[x];
            if (x + 1 < w)
                d = std::min(d, row[x + 1] + 1);
            if (y + 1 < h)
                d = std::min(d, row[x + w] + 1);
            row[x] = static_cast<unsigned char>(d);
        }
    }
    if (clock.on) {
        size_t few = 0, beside = 0;
        for (unsigned char d : far) {
            few += d == 0;
            beside += d > 0 && d <= seam;
        }
        std::fprintf(stderr, "      (%.1f%% of places are short of stand-ins and go on to the look-alikes, and %.1f%% beside them)\n",
                     100.0 * double(few) / double(far.size()), 100.0 * double(beside) / double(far.size()));
    }
    // What the surfaces made of the places beside the short ones is kept, to be run into what the look-alikes make of them.
    const Planes surfacesSaid = E;
    const Grid surfacesHad = den;
    Grid short_(w, h);
    for (size_t i = 0; i < den.v.size(); ++i) {
        short_.v[i] = far[i] <= seam ? 1.0f : 0.0f;
        if (far[i] <= seam) {
            for (int k = 0; k < 4; ++k)
                E.p[k].v[i] = Y.p[k].v[i];
            den.v[i] = 1.0f;
        } else {
            den.v[i] = std::max(den.v[i], enough);      // (kept: the look-alikes pass it by)
        }
    }
    squaresWhereShort(Y, search, agree, enough, E, den, plenty);
    clock.took("    squares, where short");
    const Sites sites = sitesOf(frame);
    if (sites.ok && turnedBelow > 0) {
        // (turned asks only where there are few, which no place the surfaces kept is)
        turned(Y, sites, search, agree, turnedBelow, E, den);
        clock.took("    turned, where short");
    }
    // walked over what has been made so far; the places the surfaces kept are walked over, not from
    // (marked, for the walk, as having more than any place could: it leaves those as they are)
    const float kept = 1e6f;
    for (size_t i = 0; i < den.v.size(); ++i) {
        if (short_.v[i] == 0 || (plenty > 0 && den.v[i] > float(plenty)))
            den.v[i] += kept;
    }
    walked(Y, search, E, den, kept);
    for (float &n : den.v) {
        if (n >= kept)
            n -= kept;
    }
    clock.took("    walked, where short");
    // Beside the short places: the further from them, the more of the surfaces' answer.
    for (size_t i = 0; i < den.v.size(); ++i) {
        if (far[i] == 0 || far[i] > seam)
            continue;
        const float t = float(far[i]) / float(seam + 1);
        for (int k = 0; k < 4; ++k)
            E.p[k].v[i] = t * surfacesSaid.p[k].v[i] + (1 - t) * E.p[k].v[i];
        den.v[i] = t * surfacesHad.v[i] + (1 - t) * den.v[i];
    }
    // Going easy on what is in focus: some of what the cleaning took off is left on. (Where
    // the squares about a place are off by 0.9 on the whole, a little; by 2.2, all that is to
    // be left. Noise alone has them off by nothing, and a blurred background by half at most.)
    // And on faces, in focus or not: skin with no grain at all is the one place a cleaning
    // shows. (As much again by half as for what is in focus, on a face that is surely one;
    // less on one that only may be.)
    Grid leave;
    if (easeGiven && easeGiven->v.size() == den.v.size()) {
        leave = *easeGiven;
    } else if (ease > 0) {
        leave = Grid(w, h, 0.0f);
        if (!detail.isNull()) {
            const float from = 0.9f, full = 2.2f;
            for (size_t i = 0; i < leave.v.size(); ++i) {
                const float t = std::min(1.0f, std::max(0.0f, (detail.v[i] - from) / (full - from)));
                leave.v[i] = float(ease) * t * t * (3 - 2 * t);
            }
        }
        clock.took("    going easy where it is in focus");
        Grid light(w, h);       // (the four colours' stabilised readings, averaged: each is off by 1, so this by a half)
        for (size_t i = 0; i < light.v.size(); ++i)
            light.v[i] = 0.25f * (Y.p[0].v[i] + Y.p[1].v[i] + Y.p[2].v[i] + Y.p[3].v[i]);
        std::vector<Face> faces = facesIn(light, frame.turn, 0.5f);
        for (const Face &f : faces) {
            const float sure = std::min(1.0f, std::max(0.0f, (f.evidence - kFaceEnough) / kFaceEnough));
            const Grid on = faceMask({f}, w, h);
            const float most = float(1.5 * ease) * (0.5f + 0.5f * sure);
            for (size_t i = 0; i < leave.v.size(); ++i)
                leave.v[i] = std::max(leave.v[i], most * on.v[i]);
        }
        clock.took("    faces found");
    }
    if (!leave.isNull()) {
        for (int k = 0; k < 4; ++k) {
            for (size_t i = 0; i < leave.v.size(); ++i)
                E.p[k].v[i] += leave.v[i] * (Y.p[k].v[i] - E.p[k].v[i]);
        }
    }
    if (easeMade)
        *easeMade = leave;
    if (standIns)
        *standIns = std::move(den);
    return E;
}

Planes columns(const Planes &Y, const RawFrame &frame, Grid *standIns, int search, int patch, double agree)
{
    Planes E;
    Grid den;
    Clock clock;
    squares(Y, search, patch, agree, E, den);
    clock.took("    squares (shifted look-alikes)");
    const Sites sites = sitesOf(frame);
    if (sites.ok && patch == 1) {
        if (clock.on) {
            size_t few = 0;
            for (float n : den.v)
                few += n < 20;
            std::fprintf(stderr, "      (%.1f%% of places had fewer than 20 look-alikes and go on to 'turned')\n", 100.0 * double(few) / double(den.v.size()));
        }
        turned(Y, sites, search, agree, 20, E, den);
        clock.took("    turned (rotated and mirrored look-alikes)");
    }
    walked(Y, search, E, den);
    clock.took("    walked (its own side of an edge)");
    if (standIns)
        *standIns = std::move(den);
    return E;
}

Grid cleanedMosaic(const Grid &mosaic, const RawFrame &frame, const NoiseModel &noise, const Grid *easeGiven, Grid *easeMade)
{
    Grid out = mosaic;      // (an odd last row or column is no plane's: it stays as it was)
    // (BB_CLEAN_BEFORE: the look-alikes found about every place, as it was done at first: to lay the two side by side)
    const Planes Y = stabilised(planesOf(mosaic, frame), noise);
    // (BB_CLEAN_HARD: nothing held back where the picture is in focus)
    const double ease = qEnvironmentVariableIsSet("BB_CLEAN_HARD") ? 0.0 : 0.3;
    weave(unstabilised(qEnvironmentVariableIsSet("BB_CLEAN_BEFORE") ? columns(Y, frame)
                                                                    : columnsQuick(Y, frame, nullptr, 1024, 10, 1.5, 4, 20, 1.5, 200, ease, easeGiven, easeMade),
                       noise), frame, out);
    return out;
}

Grid renoised(const Grid &mosaic, const NoiseModel &noise, quint32 seed)
{
    Grid out(mosaic.w, mosaic.h);
    const float a = float(noise.a), read = float(std::sqrt(std::max(noise.b, 0.0)));
    shareOut(mosaic.h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            std::seed_seq seq{seed, quint32(y)};        // a row's draw is its own, whichever thread makes it
            std::mt19937 rng(seq);
            std::normal_distribution<float> normal(0.0f, 1.0f);
            std::uniform_real_distribution<float> uniform(0.0f, 1.0f);
            const float *src = mosaic.row(y);
            float *dst = out.row(y);
            for (int x = 0; x < mosaic.w; ++x) {
                // the photons counted (Poisson: by Knuth's way for a few, a rounded Gaussian for many), then the read noise
                const float mean = std::max(src[x], 0.0f) / a;
                float electrons;
                if (mean < 30) {
                    const float limit = std::exp(-mean);
                    int k = 0;
                    float p = 1;
                    do {
                        ++k;
                        p *= uniform(rng);
                    } while (p > limit);
                    electrons = float(k - 1);
                } else {
                    electrons = std::max(0.0f, std::floor(mean + std::sqrt(mean) * normal(rng) + 0.5f));
                }
                dst[x] = electrons * a + read * normal(rng);
            }
        }
    });
    return out;
}

// ---- a file, start to finish ---------------------------------------------------------------

namespace {

// What the sharpening adds, as it is written down: to 1 part in 32767 of its square root, so
// that small amounts are kept finely. Put through that here too, a fresh cleaning and one
// read back are the same picture to the last bit.
inline qint16 written(float v)
{
    const float r = std::sqrt(std::min(std::fabs(v), 1.0f)) * 32767.0f;
    return qint16(v < 0 ? -std::lround(r) : std::lround(r));
}
inline float readBack(qint16 q)
{
    const float r = float(q) / 32767.0f;
    return q < 0 ? -r * r : r * r;
}
void asKept(Grid &add)
{
    for (float &v : add.v)
        v = readBack(written(v));
}

// The last of it: what the sharpening adds put on each colour, the camera's colours made
// the screen's, and how bright the picture is to start out.
void finish(Grid rgb[3], const Grid &add, const RawFrame &frame, const QString &rawPath, Brightness brightness, CleanedLight &result)
{
    if (!add.isNull()) {
        for (int c = 0; c < 3; ++c) {
            for (size_t i = 0; i < rgb[c].v.size(); ++i)
                rgb[c].v[i] = std::max(rgb[c].v[i] + add.v[i], 0.0f);
        }
    }
    toSrgb(rgb, frame);
    result.gain = baseGain(rgb, brightness, brightness == Brightness::Camera ? rawPreview(rawPath, 512) : QImage());
    result.frame = frame;
    result.frame.mosaic.clear();
    for (int c = 0; c < 3; ++c)
        result.srgb[c] = std::move(rgb[c]);
}

const quint32 kKeptMagic = 0x4C434242;      // "BBCL"
const quint32 kKeptVersion = 1;
struct KeptHead {
    qint32 width = 0, height = 0;
    qint64 rawSize = 0, rawTime = 0;        // the RAW file it is of, as it was
    double a = 0, b = 0, blur = 0;
    qint32 edges = 0;
    bool ok = false;
};

KeptHead readHead(QDataStream &in)
{
    KeptHead h;
    quint32 magic = 0, version = 0;
    in >> magic >> version;
    if (magic != kKeptMagic || version != kKeptVersion)
        return h;
    in >> h.width >> h.height >> h.rawSize >> h.rawTime >> h.a >> h.b >> h.blur >> h.edges;
    h.ok = in.status() == QDataStream::Ok;
    return h;
}

bool keep(const QString &rawPath, const QString &projectPath, const RawFrame &frame, const Grid &cleaned, const Grid &add, const CleanedLight &result)
{
    const QString path = keptCleaningPath(rawPath, projectPath);
    QDir().mkpath(QFileInfo(path).absolutePath());
    // the cleaned readings as the file's own are: whole numbers, black and all
    QVector<quint16> readings(cleaned.w * cleaned.h);
    for (int y = 0; y < cleaned.h; ++y) {
        const float *src = cleaned.row(y);
        quint16 *dst = readings.data() + size_t(y) * cleaned.w;
        for (int x = 0; x < cleaned.w; ++x)
            dst[x] = quint16(qBound(0.0f, std::nearbyint(src[x] + frame.black[y & 1][x & 1]), 65535.0f));
    }
    QVector<qint16> added(int(add.v.size()));
    for (size_t i = 0; i < add.v.size(); ++i)
        added[int(i)] = written(add.v[i]);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&file);
    out.setVersion(QDataStream::Qt_5_12);
    const QFileInfo raw(rawPath);
    out << kKeptMagic << kKeptVersion << qint32(cleaned.w) << qint32(cleaned.h) << qint64(raw.size()) << qint64(raw.lastModified().toMSecsSinceEpoch())
        << result.noise.a << result.noise.b << result.blur << qint32(result.edges);
    out << qCompress(reinterpret_cast<const uchar *>(readings.constData()), int(readings.size() * sizeof(quint16)), 3);
    out << qCompress(reinterpret_cast<const uchar *>(added.constData()), int(added.size() * sizeof(qint16)), 3);
    return out.status() == QDataStream::Ok && file.commit();
}

Grid luminanceOf(const Grid rgb[3])
{
    Grid L(rgb[0].w, rgb[0].h);
    for (size_t i = 0; i < L.v.size(); ++i)
        L.v[i] = 0.25f * rgb[0].v[i] + 0.5f * rgb[1].v[i] + 0.25f * rgb[2].v[i];
    return L;
}

}  // namespace

CleanedLight cleanLight(const QString &rawPath, Brightness brightness, const std::function<void(int)> &said, const std::atomic_bool *stop, const QString &keepIn)
{
    CleanedLight result;
    const auto fail = [&result](const QString &why) {
        result.error = why;
        return result;
    };
    const auto at = [&](int percent) {
        if (said)
            said(percent);
        return !(stop && stop->load());
    };
    Clock clock;
    RawFile file(rawPath);
    if (!file.isOpen())
        return fail(file.error());
    clock.took("read and unpack the RAW file");
    const RawFrame &frame = file.frame();
    const Grid mosaic = mosaicOf(frame);
    const Planes planes = planesOf(mosaic, frame);
    if (planes.p[0].isNull())
        return fail(QStringLiteral("Not a sensor with the usual pattern of red, green and blue"));
    result.noise = measureNoise(planes, whiteOf(frame));
    clock.took("measure the noise (the two greens)");
    if (result.noise.isNull())
        return fail(QStringLiteral("Too small a picture, or too busy a one, to measure its noise from"));
    if (!at(3))
        return fail(QStringLiteral("Stopped"));

    // cleaned, and developed as far as linear light
    Grid left;      // how much was left on at each place, for being in focus: the cleanings again leave the same
    const Grid cleaned = cleanedMosaic(mosaic, frame, result.noise, nullptr, &left);
    clock.took("CLEANING, the picture itself");
    if (!at(25))
        return fail(QStringLiteral("Stopped"));

    // One draw of the noise the cleaning leaves in: the measured noise put back on the
    // cleaned mosaic twice, each cleaned again and developed. The two differ by noise
    // that got through, and nothing else.
    // A cleaning takes every core but one thing at a time, and LibRaw's developing takes
    // one core: so the two cleanings go on behind, one after the other; each is developed
    // as it is done, by a second opening of the file; and what is cleaned already is
    // developed here meanwhile.
    std::promise<Grid> first, second;
    std::future<Grid> recleaned[2] = {first.get_future(), second.get_future()};
    const NoiseModel noise = result.noise;
    Grid draws[2];
    // (a future's own end waits for what it started, whichever way this is left)
    const std::future<void> behind = std::async(std::launch::async, [&cleaned, &frame, &first, &second, &left, noise] {
        first.set_value(cleanedMosaic(renoised(cleaned, noise, 101), frame, noise, &left));
        second.set_value(cleanedMosaic(renoised(cleaned, noise, 202), frame, noise, &left));
    });
    std::future<QString> drawn = std::async(std::launch::async, [&recleaned, &draws, rawPath] {
        RawFile other(rawPath);
        for (int i = 0; i < 2; ++i) {
            const Grid mosaicAgain = recleaned[i].get();
            Grid again[3];
            if (!other.isOpen() || !other.linear(&mosaicAgain, again))
                return other.error();
            draws[i] = luminanceOf(again);
        }
        return QString();
    });
    Grid rgb[3];
    if (!file.linear(&cleaned, rgb))
        return fail(file.error());
    const Grid L = luminanceOf(rgb);
    clock.took("demosaic (LibRaw), with the cleanings again going on behind");

    // One draw of what the Bayer pattern costs a picture like this: the developed picture
    // put through the pattern again and developed again. (What LibRaw's numbers are of the
    // mosaic's is found first, a colour at a time.)
    const Planes cleanedPlanes = planesOf(cleaned, frame);
    double factor[3] = {};
    {
        const Sites s = sitesOf(frame);
        const int colourOf[4] = {0, 1, 1, 2};
        double num[3] = {}, den[3] = {};
        for (int k = 0; k < 4; ++k) {
            const Grid &plane = cleanedPlanes.p[k], &got = rgb[colourOf[k]];
            for (int y = 0; y < plane.h; ++y) {
                for (int x = 0; x < plane.w; ++x) {
                    const double g = got.at(2 * y + s.y[k], 2 * x + s.x[k]), p = plane.at(y, x);
                    if (g < 0.9) {
                        num[colourOf[k]] += g * p;
                        den[colourOf[k]] += p * p;
                    }
                }
            }
        }
        for (int c = 0; c < 3; ++c) {
            if (!(den[c] > 0 && num[c] > 0))
                return fail(QStringLiteral("Nothing in the picture to go by"));
            factor[c] = num[c] / den[c];
        }
    }
    Grid through = mosaic;
    for (int y = 0; y < through.h; ++y) {
        for (int x = 0; x < through.w; ++x) {
            const int c = frame.colour[y & 1][x & 1];
            through.at(y, x) = float(rgb[c].at(y, x) / factor[c]);
        }
    }
    Grid again[3];
    if (!file.linear(&through, again))
        return fail(file.error());
    Grid cost = luminanceOf(again);
    for (size_t i = 0; i < cost.v.size(); ++i)
        cost.v[i] -= L.v[i];
    clock.took("what the Bayer pattern costs (a demosaic)");
    through = Grid();
    if (!at(50))
        return fail(QStringLiteral("Stopped"));
    const QString wrongWithDraws = drawn.get();
    clock.took("  (waiting for the cleanings again, and their developing)");
    if (!wrongWithDraws.isEmpty())
        return fail(wrongWithDraws);
    if (!at(76))
        return fail(QStringLiteral("Stopped"));
    Grid leftIn(L.w, L.h);
    for (size_t i = 0; i < L.v.size(); ++i)
        leftIn.v[i] = (draws[0].v[i] - draws[1].v[i]) / float(std::sqrt(2.0));
    draws[0] = draws[1] = Grid();
    for (Grid &g : again)
        g = Grid();

    // the blur, from the edges; then undone
    Grid level(L.w, L.h);
    {
        Grid squares(L.w, L.h);
        for (size_t i = 0; i < L.v.size(); ++i)
            squares.v[i] = leftIn.v[i] * leftIn.v[i];
        level = boxMean(squares, 6);
        for (float &v : level.v)
            v = std::sqrt(std::max(v, 1e-12f));
    }
    clock.took("how much noise is left, place by place");
    result.blur = blurOf(L, level, &result.edges);
    clock.took("measure the blur from the edges");
    level = Grid();
    if (!at(80))
        return fail(QStringLiteral("Stopped"));
    Grid add;
    if (result.blur > 0) {
        add = sharpened(L, result.blur, {&leftIn, &cost});
        for (size_t i = 0; i < add.v.size(); ++i)
            add.v[i] -= L.v[i];
        asKept(add);
    }
    clock.took("SHARPENING (Richardson-Lucy, then by scale)");
    if (!at(92))
        return fail(QStringLiteral("Stopped"));
    if (!keepIn.isEmpty())
        keep(rawPath, keepIn, frame, cleaned, add, result);        // (if it cannot be written, it is only not kept)
    clock.took("write the kept cleaning");
    finish(rgb, add, frame, rawPath, brightness, result);
    clock.took("colours and starting brightness");
    at(100);
    return result;
}

QImage originalPicture(const QString &rawPath, double gain)
{
    if (!isRawExt(extOf(rawPath)))
        return loadImage(rawPath);
    RawFile file(rawPath);
    Grid plain[3];
    if (!file.isOpen() || !file.linear(nullptr, plain))
        return QImage();
    toSrgb(plain, file.frame());
    return developed(plain, file.frame(), gain, Look());
}

CleanedLight pictureLight(const QString &path, int bound)
{
    CleanedLight result;
    const QImage picture = loadImage(path, bound).convertToFormat(QImage::Format_RGB888);
    if (picture.isNull()) {
        result.error = QStringLiteral("The picture could not be read");
        return result;
    }
    float undo[256];
    for (int v = 0; v < 256; ++v) {
        const float c = v / 255.0f;
        undo[v] = c < 0.081f ? c / 4.5f : std::pow((c + 0.099f) / 1.099f, 1.0f / 0.45f);
    }
    for (Grid &g : result.srgb)
        g = Grid(picture.width(), picture.height());
    for (int y = 0; y < picture.height(); ++y) {
        const uchar *line = picture.constScanLine(y);
        for (int x = 0; x < picture.width(); ++x) {
            for (int c = 0; c < 3; ++c)
                result.srgb[c].at(y, x) = undo[line[3 * x + c]];
        }
    }
    result.gain = 1;        // (as it was: the frame has no turn, the picture being upright already)
    return result;
}

CleanedLight plainLight(const QString &rawPath, Brightness brightness)
{
    if (!isRawExt(extOf(rawPath)))
        return pictureLight(rawPath);
    CleanedLight result;
    RawFile file(rawPath);
    Grid rgb[3];
    if (!file.isOpen() || !file.linear(nullptr, rgb)) {
        result.error = file.error();
        return result;
    }
    finish(rgb, Grid(), file.frame(), rawPath, brightness, result);
    return result;
}

static std::atomic_int g_foreground{0};

Foreground::Foreground()
{
    ++g_foreground;
}

Foreground::~Foreground()
{
    --g_foreground;
}

bool foregroundCleaning()
{
    return g_foreground.load() > 0;
}

QString keptCleaningPath(const QString &rawPath, const QString &projectPath)
{
    return projectPath + "/.cleaned/" + QFileInfo(rawPath).fileName() + ".bbclean";
}

bool hasKeptCleaning(const QString &rawPath, const QString &projectPath)
{
    QFile file(keptCleaningPath(rawPath, projectPath));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QDataStream in(&file);
    in.setVersion(QDataStream::Qt_5_12);
    const KeptHead head = readHead(in);
    const QFileInfo raw(rawPath);
    return head.ok && head.rawSize == raw.size() && head.rawTime == raw.lastModified().toMSecsSinceEpoch();
}

CleanedLight keptLight(const QString &rawPath, const QString &projectPath, Brightness brightness)
{
    CleanedLight result;
    if (!hasKeptCleaning(rawPath, projectPath))
        return result;
    QFile kept(keptCleaningPath(rawPath, projectPath));
    if (!kept.open(QIODevice::ReadOnly))
        return result;
    QDataStream in(&kept);
    in.setVersion(QDataStream::Qt_5_12);
    const KeptHead head = readHead(in);
    QByteArray readingsPacked, addedPacked;
    in >> readingsPacked >> addedPacked;
    const QByteArray readings = qUncompress(readingsPacked), added = qUncompress(addedPacked);
    RawFile file(rawPath);
    const qint64 places = qint64(head.width) * head.height;
    if (in.status() != QDataStream::Ok || !file.isOpen() || file.frame().width != head.width || file.frame().height != head.height
        || readings.size() != places * qint64(sizeof(quint16)) || (!added.isEmpty() && added.size() != places * qint64(sizeof(qint16))))
        return result;         // (not whole, or not this file's: it is cleaned afresh)
    const RawFrame &frame = file.frame();
    Grid cleaned(head.width, head.height);
    const quint16 *from = reinterpret_cast<const quint16 *>(readings.constData());
    for (int y = 0; y < cleaned.h; ++y) {
        float *dst = cleaned.row(y);
        for (int x = 0; x < cleaned.w; ++x)
            dst[x] = float(from[size_t(y) * cleaned.w + x]) - frame.black[y & 1][x & 1];
    }
    Grid add;
    if (!added.isEmpty()) {
        add = Grid(head.width, head.height);
        const qint16 *more = reinterpret_cast<const qint16 *>(added.constData());
        for (size_t i = 0; i < add.v.size(); ++i)
            add.v[i] = readBack(more[i]);
    }
    Grid rgb[3];
    if (!file.linear(&cleaned, rgb))
        return result;
    result.noise.a = head.a;
    result.noise.b = head.b;
    result.blur = head.blur;
    result.edges = head.edges;
    finish(rgb, add, frame, rawPath, brightness, result);
    return result;
}

Cleaned cleanPicture(const QString &rawPath, const CleanOptions &options, const std::function<void(int)> &said, const std::atomic_bool *stop)
{
    Cleaned result;
    const CleanedLight light = cleanLight(rawPath, options.brightness, said, stop);
    result.noise = light.noise;
    result.blur = light.blur;
    result.edges = light.edges;
    result.error = light.error;
    if (light.isNull())
        return result;
    result.picture = developed(light.srgb, light.frame, light.gain, options.look);
    if (options.original)
        result.original = originalPicture(rawPath, light.gain);
    return result;
}

}  // namespace bb
