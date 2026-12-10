#include "sharpen.h"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace bb {

namespace {

// Past an edge, the picture mirrored: (d c b a | a b c d | d c b a), the edge's own reading twice...
inline int mirroredTwice(int i, int n)
{
    while (i < 0 || i >= n)
        i = i < 0 ? -i - 1 : 2 * n - 1 - i;
    return i;
}
// ...or once: (d c b | a b c d | c b a).
inline int mirroredOnce(int i, int n)
{
    if (n == 1)
        return 0;
    while (i < 0 || i >= n)
        i = i < 0 ? -i : 2 * (n - 1) - i;
    return i;
}

// The scales, finest first: each is what one Gaussian blur keeps and the next, wider, does not.
const double kLadder[] = {0.6, 0.85, 1.2, 1.7, 2.4, 3.4, 4.8, 6.8};
const int kRungs = int(sizeof kLadder / sizeof kLadder[0]);

Grid less(const Grid &a, const Grid &b)
{
    Grid out(a.w, a.h);
    shareOut(a.h, [&](int from, int to) {
        for (size_t i = size_t(from) * a.w, end = size_t(to) * a.w; i < end; ++i)
            out.v[i] = a.v[i] - b.v[i];
    });
    return out;
}

Grid squared(const Grid &a)
{
    Grid out(a.w, a.h);
    shareOut(a.h, [&](int from, int to) {
        for (size_t i = size_t(from) * a.w, end = size_t(to) * a.w; i < end; ++i)
            out.v[i] = a.v[i] * a.v[i];
    });
    return out;
}

}  // namespace

namespace {

// x blurred into out. `down` is somewhere to work, the same size: a picture's worth of memory
// asked for afresh for every blur costs more than the blur does.
void gaussianInto(const Grid &x, double sigma, Grid &out, Grid &down)
{
    const int r = int(4.0 * sigma + 0.5);
    std::vector<float> k(size_t(2 * r + 1));
    {
        std::vector<double> exact(k.size());
        double sum = 0;
        for (int i = -r; i <= r; ++i)
            sum += exact[size_t(i + r)] = std::exp(-0.5 * i * i / (sigma * sigma));
        for (size_t i = 0; i < k.size(); ++i)
            k[i] = float(exact[i] / sum);
    }
    const int w = x.w, h = x.h;
    if (down.w != w || down.h != h)
        down = Grid(w, h);
    if (out.w != w || out.h != h)
        out = Grid(w, h);
    // Each way, a row is built up a weight at a time: the whole row times the one weight, which
    // the processor does several places at once.
    // down the columns
    shareOut(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            float *__restrict dst = down.row(y);
            for (int i = -r; i <= r; ++i) {
                const float *__restrict src = x.row(mirroredTwice(y + i, h));
                const float weight = k[size_t(i + r)];
                if (i == -r) {
                    for (int c = 0; c < w; ++c)
                        dst[c] = weight * src[c];
                } else {
                    for (int c = 0; c < w; ++c)
                        dst[c] += weight * src[c];
                }
            }
        }
    });
    // along the rows
    shareOut(h, [&](int from, int to) {
        std::vector<float> line(size_t(w + 2 * r));
        for (int y = from; y < to; ++y) {
            const float *src = down.row(y);
            for (int c = -r; c < w + r; ++c)
                line[size_t(c + r)] = src[mirroredTwice(c, w)];
            float *__restrict dst = out.row(y);
            for (int i = 0; i <= 2 * r; ++i) {
                const float *__restrict at = line.data() + i;
                const float weight = k[size_t(i)];
                if (i == 0) {
                    for (int c = 0; c < w; ++c)
                        dst[c] = weight * at[c];
                } else {
                    for (int c = 0; c < w; ++c)
                        dst[c] += weight * at[c];
                }
            }
        }
    });
}

// The mean of x over squares of 2 r + 1 into out; `along` is somewhere to work.
void boxMeanInto(const Grid &x, int r, Grid &out, std::vector<double> &along)
{
    const int w = x.w, h = x.h, n = 2 * r + 1;
    // along the rows, kept exact
    along.resize(size_t(w) * size_t(h));
    if (out.w != w || out.h != h)
        out = Grid(w, h);
    shareOut(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            const float *src = x.row(y);
            double *dst = along.data() + size_t(y) * w;
            double s = 0;
            for (int c = -r; c <= r; ++c)
                s += src[mirroredOnce(c, w)];
            dst[0] = s;
            for (int c = 1; c < w; ++c) {
                s += double(src[mirroredOnce(c + r, w)]) - double(src[mirroredOnce(c - r - 1, w)]);
                dst[c] = s;
            }
        }
    });
    // down the columns, a stretch of columns to a thread
    const double each = 1.0 / (double(n) * n);
    shareOut(w, [&](int from, int to) {
        std::vector<double> s(size_t(to - from), 0.0);
        for (int i = -r; i <= r; ++i) {
            const double *src = along.data() + size_t(mirroredOnce(i, h)) * w;
            for (int c = from; c < to; ++c)
                s[size_t(c - from)] += src[c];
        }
        for (int y = 0; y < h; ++y) {
            if (y > 0) {
                const double *in = along.data() + size_t(mirroredOnce(y + r, h)) * w;
                const double *gone = along.data() + size_t(mirroredOnce(y - r - 1, h)) * w;
                for (int c = from; c < to; ++c)
                    s[size_t(c - from)] += in[c] - gone[c];
            }
            float *dst = out.row(y);
            for (int c = from; c < to; ++c)
                dst[c] = float(s[size_t(c - from)] * each);
        }
    });
}

}  // namespace

Grid gaussian(const Grid &x, double sigma)
{
    Grid out, down;
    gaussianInto(x, sigma, out, down);
    return out;
}

Grid boxMean(const Grid &x, int r)
{
    Grid out;
    std::vector<double> along;
    boxMeanInto(x, r, out, along);
    return out;
}

// ---- the blur, from the picture's own sharpest edges -----------------------------------

namespace {

const int kAcross = 12;                 // readings across an edge
struct Edge {
    double score;                       // how far it stands above the noise
    double p[kAcross];                  // its readings, from 0 on one side to 1 on the other
};

// Edges that cross the rows of A (so run up and down it), each with a flat stretch either side.
void edgesAcross(const Grid &A, const Grid &N, std::vector<Edge> &found)
{
    const int w = A.w, h = A.h, half = kAcross / 2;
    std::mutex gather;
    shareOut(h, [&](int from, int to) {
        std::vector<Edge> mine;
        for (int y = std::max(from, 3); y < std::min(to, h - 3); ++y) {
            const float *a = A.row(y), *n = N.row(y);
            for (int x = half; x < w - half - 1; ++x) {
                const float mag = std::fabs(a[x + 1] - a[x]);
                // steepest here of this row's three, and well above the noise
                if (!(mag >= std::fabs(a[x] - a[x - 1]) && mag > std::fabs(a[x + 2] - a[x + 1]) && mag > 6 * n[x + 1]))
                    continue;
                double prof[kAcross];
                for (int i = 0; i < kAcross; ++i)
                    prof[i] = a[x - (half - 1) + i];
                const double left = (prof[0] + prof[1] + prof[2]) / 3, right = (prof[kAcross - 3] + prof[kAcross - 2] + prof[kAcross - 1]) / 3;
                const double step = right - left, size = std::fabs(step);
                if (!(size > 12 * double(n[x])))
                    continue;
                const auto spread = [](const double *v) { return std::max({v[0], v[1], v[2]}) - std::min({v[0], v[1], v[2]}); };
                if (!(std::max(spread(prof), spread(prof + kAcross - 3)) < 0.08 * size))
                    continue;
                // the same edge two rows up and two down, at the same place: it runs straight across
                bool straight = true;
                for (int dy : {-2, 2}) {
                    const float *other = A.row(y + dy);
                    double worst = 0;
                    for (int i = 0; i < kAcross; ++i)
                        worst = std::max(worst, std::fabs(double(other[x - (half - 1) + i]) - prof[i]));
                    straight = straight && worst < 0.25 * size;
                }
                if (!straight)
                    continue;
                Edge e;
                e.score = size / double(n[x]);
                for (int i = 0; i < kAcross; ++i)
                    e.p[i] = (prof[i] - left) / step;
                mine.push_back(e);
            }
        }
        std::lock_guard<std::mutex> lock(gather);
        found.insert(found.end(), mine.begin(), mine.end());
    });
}

Grid turned(const Grid &x)
{
    Grid t(x.h, x.w);
    shareOut(x.w, [&](int from, int to) {
        for (int c = from; c < to; ++c) {
            float *dst = t.row(c);
            for (int y = 0; y < x.h; ++y)
                dst[y] = x.at(y, c);
        }
    });
    return t;
}

double quantile(std::vector<float> v, double q)        // (as numpy's: between the two readings either side)
{
    std::sort(v.begin(), v.end());
    const double at = q * double(v.size() - 1);
    const size_t lo = size_t(at);
    const size_t hi = std::min(lo + 1, v.size() - 1);
    return v[lo] + (at - double(lo)) * (double(v[hi]) - v[lo]);
}

}  // namespace

std::vector<float> edgeWidths(const Grid &L, const Grid &noise)
{
    // Blurred steps to fit an edge with: every width, and every place between two photosites the step may sit.
    std::vector<double> sigmas, centres;
    for (int i = 0; 0.30 + 0.05 * i < 3.01; ++i)
        sigmas.push_back(0.30 + 0.05 * i);
    for (int i = 0; -0.7 + 0.1 * i < 0.71; ++i)
        centres.push_back(-0.7 + 0.1 * i);
    const size_t models = sigmas.size() * centres.size();
    std::vector<double> model(models * kAcross), mm(models);
    for (size_t s = 0; s < sigmas.size(); ++s) {
        for (size_t c = 0; c < centres.size(); ++c) {
            const size_t m = s * centres.size() + c;
            double sum = 0;
            for (int i = 0; i < kAcross; ++i) {
                const double t = i - (kAcross - 1) / 2.0;
                const double v = 0.5 * std::erfc(-(t - centres[c]) / sigmas[s] / std::sqrt(2.0));
                model[m * kAcross + size_t(i)] = v;
                sum += v * v;
            }
            mm[m] = sum;
        }
    }

    std::vector<float> widths;
    const Grid Lt = turned(L), Nt = turned(noise);
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<Edge> edges;
        edgesAcross(pass == 0 ? L : Lt, pass == 0 ? noise : Nt, edges);
        const size_t most = 40000;          // the strongest, if there are more
        if (edges.size() > most) {
            std::partial_sort(edges.begin(), edges.begin() + most, edges.end(), [](const Edge &a, const Edge &b) { return a.score > b.score; });
            edges.resize(most);
        }
        std::vector<float> fitted(edges.size(), -1.0f);
        shareOut(int(edges.size()), [&](int from, int to) {
            for (int e = from; e < to; ++e) {
                const double *p = edges[size_t(e)].p;
                double pp = 0;
                for (int i = 0; i < kAcross; ++i)
                    pp += p[i] * p[i];
                double best = 1e300;
                size_t which = 0;
                for (size_t m = 0; m < models; ++m) {
                    double dot = 0;
                    const double *mo = model.data() + m * kAcross;
                    for (int i = 0; i < kAcross; ++i)
                        dot += p[i] * mo[i];
                    const double sse = pp - 2 * dot + mm[m];
                    if (sse < best) {
                        best = sse;
                        which = m;
                    }
                }
                if (best / kAcross < 0.0015)        // it is a blurred step, near enough
                    fitted[size_t(e)] = float(sigmas[which / centres.size()]);
            }
        });
        for (float f : fitted) {
            if (f > 0)
                widths.push_back(f);
        }
    }
    return widths;
}

double blurOf(const Grid &L, const Grid &noise, int *edges)
{
    const std::vector<float> widths = edgeWidths(L, noise);
    if (edges)
        *edges = int(widths.size());
    // Most edges in a picture are not steps in focus, and read wider than the camera
    // draws; none can read narrower, but for the fit's own scatter.
    return widths.size() < 50 ? 0.0 : quantile(widths, 0.02);
}

// ---- undoing it ---------------------------------------------------------------------------

Grid richardsonLucy(const Grid &L, double sigma, int rounds)
{
    const float floor = 1e-6f * *std::max_element(L.v.begin(), L.v.end());
    Grid y(L.w, L.h), x;
    for (size_t i = 0; i < L.v.size(); ++i)
        y.v[i] = std::max(L.v[i], floor);
    x = y;
    Grid ratio(L.w, L.h), blurred, correction, work;
    for (int round = 0; round < rounds; ++round) {
        // what picture, blurred, would give this one?
        gaussianInto(x, sigma, blurred, work);
        shareOut(L.h, [&](int from, int to) {
            for (size_t i = size_t(from) * L.w, end = size_t(to) * L.w; i < end; ++i)
                ratio.v[i] = y.v[i] / std::max(blurred.v[i], floor);
        });
        gaussianInto(ratio, sigma, correction, work);
        shareOut(L.h, [&](int from, int to) {
            for (size_t i = size_t(from) * L.w, end = size_t(to) * L.w; i < end; ++i)
                x.v[i] *= correction.v[i];
        });
    }
    return x;
}

Grid sharpened(const Grid &L, double sigma, const std::vector<const Grid *> &wrong)
{
    const Grid add = less(richardsonLucy(L, sigma), L);        // what undoing the blur would add
    // Scale by scale, finest first: of each picture, what the blur before kept and this one does not.
    std::vector<const Grid *> whole = {&add, &L};
    whole.insert(whole.end(), wrong.begin(), wrong.end());
    std::vector<Grid> before(whole.size()), after(whole.size());
    for (size_t i = 0; i < whole.size(); ++i)
        before[i] = *whole[i];
    Grid out = L, v(L.w, L.h), part, there, band(L.w, L.h), work;
    std::vector<double> along;
    // what one picture has at this scale, squared: what the blur before kept of it and this one does not
    const auto bandOf = [&](size_t i) {
        const Grid &b = before[i], &a = after[i];
        shareOut(L.h, [&](int from, int to) {
            for (size_t k = size_t(from) * L.w, end = size_t(to) * L.w; k < end; ++k) {
                const float d = b.v[k] - a.v[k];
                band.v[k] = d * d;
            }
        });
    };
    for (int j = 0; j < kRungs; ++j) {
        // (a blur of the blur before: two Gaussians one after the other are one, whose sigma squared is the two's added)
        const double more = std::sqrt(kLadder[j] * kLadder[j] - (j > 0 ? kLadder[j - 1] * kLadder[j - 1] : 0.0));
        for (size_t i = 0; i < whole.size(); ++i)
            gaussianInto(before[i], more, after[i], work);
        const int r = std::max(2, int(std::ceil(2.5 * kLadder[j])));
        std::fill(v.v.begin(), v.v.end(), 0.0f);                // what is wrong there at this scale
        for (size_t i = 2; i < whole.size(); ++i) {
            bandOf(i);
            boxMeanInto(band, 2 * r, part, along);
            shareOut(L.h, [&](int from, int to) {
                for (size_t k = size_t(from) * L.w, end = size_t(to) * L.w; k < end; ++k)
                    v.v[k] += part.v[k];
            });
        }
        bandOf(1);
        boxMeanInto(band, r, there, along);                     // what is there at this scale
        const Grid &a0 = before[0], &a1 = after[0];
        shareOut(L.h, [&](int from, int to) {
            for (size_t k = size_t(from) * L.w, end = size_t(to) * L.w; k < end; ++k) {
                const float picture = std::max(there.v[k] - v.v[k], 0.0f);
                out.v[k] += picture / (picture + v.v[k] + 1e-30f) * (a0.v[k] - a1.v[k]);
            }
        });
        std::swap(before, after);
    }
    // what is coarser than every scale is let through whole
    for (size_t k = 0; k < out.v.size(); ++k)
        out.v[k] += before[0].v[k];
    return out;
}

}  // namespace bb
