// Cleaning without comparing every place with every place near it.
//
// Most of a picture is not detail: it is surface, light that is level or
// changes evenly, and all that is on it is noise. That can be recognised for
// what it is, cheaply, and at once for a whole stretch of picture: a square
// of readings is noise about one even surface if, with a plane fitted through
// them, what is left over adds up to what the noise alone would leave (the
// readings are stabilised: every one is off by 1). Each of the four colours
// says how much is left over in its own readings; they judge together.
//
// A square that stands (what it leaves over is what noise would) speaks for
// every place in it: it says what its plane makes of that place. A place
// hears all the standing squares it is in, of every size, each believed by
// how many readings it is of. So a place beside an edge is spoken for by the
// squares that lie on its own side of it, and one unlucky square does not
// leave a place with nothing.
//
// A large square need not be tried about every place: one a few places along
// says nearly the same thing. So the picture is cut into cells (2 x 2 places,
// then 4 x 4, then 8 x 8), each cell keeping its readings' totals, and a
// square is four cells by four: 8 places a side on the first lattice, 16 on
// the second, 32 on the third, each moving a cell at a time. There are a
// quarter as many of each as of the one before, and a place still hears the
// sixteen squares of each size that its cell is in.
//
// What is small is looked at about every place, and only to be heard: the
// three by three and the five by five about a place, if what they leave over
// (about their own mean) is far more than noise would, say that something is
// there, and no square speaks for it. Nor does a lattice whose square about
// the place says so, nor any larger. And the squares of the smallest lattice
// are heard in the same way and do not speak: 64 readings are too few to be
// sure that nothing is there, and in a dark picture, where all the detail is
// faint beside the noise, they would smooth it away in patches. A place
// nobody speaks for is detail, or may be, and is the look-alikes' (clean.cpp).
//
// A large square is a fine instrument: it notices noise that is a twentieth
// larger than it was told. So how large the noise is is measured again here,
// from the calmest of the small squares at each brightness.
#include "clean.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace bb {

namespace {

inline int mirroredOnce(int i, int n)       // (d c b | a b c d | c b a)
{
    if (n == 1)
        return 0;
    while (i < 0 || i >= n)
        i = i < 0 ? -i : 2 * (n - 1) - i;
    return i;
}

struct Cells {
    int w = 0, h = 0, c = 1;                // how many cells, and how many places a cell is across
    std::vector<float> s1[4], s2[4], sx[4], sy[4];      // each colour's readings totalled, squared, and levered from the cell's corner
};

// The squares of one lattice: whether each stands, how far off it is, and its plane in each colour.
struct Lattice {
    int w = 0, h = 0, c = 1;                // how many squares (one starts at every cell that has three more after it)
    std::vector<float> off;
    std::vector<float> mid[4], tx[4], ty[4];    // the plane at the square's corner cell's corner, and its tilts
    // what a cell hears from the squares it is in, sixteen numbers a cell: the planes summed (at the
    // cell's corner) a colour at a time, the tilts across summed, the tilts down summed, and how many
    std::vector<float> heard;
};

}  // namespace

Planes surfaces(const Planes &Y, Grid *standIns, int lattices, double agree, double dissent, std::vector<double> *shares, int speakFrom, Grid *detail)
{
    const int K = 4, w = Y.p[0].w, h = Y.p[0].h;
    const int most = 8 << (lattices - 1);       // the largest cell... times four is the largest square
    const int pad = 4 * most;
    // (mirrored out to a whole number of the largest cells, and a largest square beyond)
    const int pw = ((w + 2 * pad + most - 1) / most) * most, ph = ((h + 2 * pad + most - 1) / most) * most;
    Grid padded[K];
    for (int k = 0; k < K; ++k) {
        padded[k] = Grid(pw, ph);
        shareOut(ph, [&](int from, int to) {
            for (int y = from; y < to; ++y) {
                const float *src = Y.p[k].row(mirroredOnce(y - pad, h));
                float *dst = padded[k].row(y);
                for (int x = 0; x < pw; ++x)
                    dst[x] = src[mirroredOnce(x - pad, w)];
            }
        });
    }

    // What is small: about each place, how far what the 3 x 3 and the 5 x 5 leave over is from
    // what noise alone would leave (the four colours' together). The worse of the two is kept.
    Grid small(pw, ph, 0.0f);
    Grid left3(pw, ph, 0.0f), left5(pw, ph, 0.0f), level5(pw, ph, 0.0f);
    {
        for (int k = 0; k < K; ++k) {
            const Grid &g = padded[k];
            shareOut(ph - 4, [&](int from, int to) {
                std::vector<float> a3(static_cast<size_t>(pw)), q3(static_cast<size_t>(pw)), a5(static_cast<size_t>(pw)), q5(static_cast<size_t>(pw));
                std::vector<float> ra3(size_t(pw) * 5), rq3(size_t(pw) * 5), ra5(size_t(pw) * 5), rq5(size_t(pw) * 5);
                // each row's totals across (of three and of five), kept for the five rows about the one being made
                const auto across = [&](int y, int slot) {
                    const float *src = g.row(y);
                    float *A3 = ra3.data() + size_t(slot) * pw, *Q3 = rq3.data() + size_t(slot) * pw;
                    float *A5 = ra5.data() + size_t(slot) * pw, *Q5 = rq5.data() + size_t(slot) * pw;
                    for (int x = 2; x < pw - 2; ++x) {
                        const float l2 = src[x - 2], l1 = src[x - 1], m = src[x], r1 = src[x + 1], r2 = src[x + 2];
                        const float a = l1 + m + r1, q = l1 * l1 + m * m + r1 * r1;
                        A3[x] = a;
                        Q3[x] = q;
                        A5[x] = a + l2 + r2;
                        Q5[x] = q + l2 * l2 + r2 * r2;
                    }
                };
                for (int y = from + 2 - 2; y < from + 2 + 2; ++y)
                    across(y, y % 5);
                for (int y = from + 2; y < to + 2; ++y) {
                    across(y + 2, (y + 2) % 5);
                    std::fill(a3.begin(), a3.end(), 0.0f);
                    std::fill(q3.begin(), q3.end(), 0.0f);
                    std::fill(a5.begin(), a5.end(), 0.0f);
                    std::fill(q5.begin(), q5.end(), 0.0f);
                    for (int j = -2; j <= 2; ++j) {
                        const size_t slot = size_t((y + j) % 5) * pw;
                        const float *A5 = ra5.data() + slot, *Q5 = rq5.data() + slot;
                        for (int x = 2; x < pw - 2; ++x) {
                            a5[size_t(x)] += A5[x];
                            q5[size_t(x)] += Q5[x];
                        }
                        if (j >= -1 && j <= 1) {
                            const float *A3 = ra3.data() + slot, *Q3 = rq3.data() + slot;
                            for (int x = 2; x < pw - 2; ++x) {
                                a3[size_t(x)] += A3[x];
                                q3[size_t(x)] += Q3[x];
                            }
                        }
                    }
                    float *l3 = left3.row(y), *l5 = left5.row(y), *lv = level5.row(y);
                    for (int x = 2; x < pw - 2; ++x) {
                        l3[x] += q3[size_t(x)] - a3[size_t(x)] * a3[size_t(x)] * (1.0f / 9.0f);
                        l5[x] += q5[size_t(x)] - a5[size_t(x)] * a5[size_t(x)] * (1.0f / 25.0f);
                        lv[x] += a5[size_t(x)] * (1.0f / 100.0f);       // (the mean of the 25, a quarter of it from each colour)
                    }
                }
            });
        }
    }

    // How large the noise really is. The readings come stabilised: every one should be off by
    // 1. A square of a thousand readings notices when they are off by 1.05 instead, and would
    // take that for something being there; and the noise that was measured is never quite the
    // noise there is. So it is measured again here, from the smallest lattice's own squares:
    // of the squares at one brightness, the calm ones are noise and nothing else (texture only
    // ever adds), and what the calmest tenth leave over, against what the calmest tenth of
    // pure noise would, says how large the noise is at that brightness. What every square
    // leaves over is then taken in units of that.
    std::vector<float> levelAt, noiseAt;        // brightness (stabilised), and the noise's power there against what was expected
    const auto noiseOf = [&](float level) {
        if (levelAt.empty())
            return 1.0f;
        const auto above = std::upper_bound(levelAt.begin(), levelAt.end(), level);
        if (above == levelAt.begin())
            return noiseAt.front();
        if (above == levelAt.end())
            return noiseAt.back();
        const size_t i = size_t(above - levelAt.begin());
        const float t = (level - levelAt[i - 1]) / std::max(levelAt[i] - levelAt[i - 1], 1e-6f);
        return noiseAt[i - 1] + t * (noiseAt[i] - noiseAt[i - 1]);
    };

    // The cells of each lattice, and then its squares.
    std::vector<Cells> cells(static_cast<size_t>(lattices));
    std::vector<Lattice> lat(static_cast<size_t>(lattices));
    for (int L = 0; L < lattices; ++L) {
        Cells &c = cells[size_t(L)];
        c.c = 2 << L;
        c.w = pw / c.c;
        c.h = ph / c.c;
        const size_t n = size_t(c.w) * c.h;
        for (int k = 0; k < K; ++k) {
            c.s1[k].resize(n);
            c.s2[k].resize(n);
            c.sx[k].resize(n);
            c.sy[k].resize(n);
            if (L == 0) {
                const Grid &g = padded[k];
                shareOut(c.h, [&](int from, int to) {
                    for (int cy = from; cy < to; ++cy) {
                        const float *r0 = g.row(2 * cy), *r1 = g.row(2 * cy + 1);
                        for (int cx = 0; cx < c.w; ++cx) {
                            const float a = r0[2 * cx], b = r0[2 * cx + 1], d = r1[2 * cx], e = r1[2 * cx + 1];
                            const size_t i = size_t(cy) * c.w + cx;
                            c.s1[k][i] = a + b + d + e;
                            c.s2[k][i] = a * a + b * b + d * d + e * e;
                            c.sx[k][i] = b + e;
                            c.sy[k][i] = d + e;
                        }
                    }
                });
            } else {
                const Cells &f = cells[size_t(L - 1)];
                const float step = float(f.c);
                shareOut(c.h, [&](int from, int to) {
                    for (int cy = from; cy < to; ++cy) {
                        for (int cx = 0; cx < c.w; ++cx) {
                            const size_t a = size_t(2 * cy) * f.w + 2 * cx, b = a + 1, d = a + f.w, e = d + 1, i = size_t(cy) * c.w + cx;
                            c.s1[k][i] = f.s1[k][a] + f.s1[k][b] + f.s1[k][d] + f.s1[k][e];
                            c.s2[k][i] = f.s2[k][a] + f.s2[k][b] + f.s2[k][d] + f.s2[k][e];
                            c.sx[k][i] = f.sx[k][a] + f.sx[k][b] + f.sx[k][d] + f.sx[k][e] + step * (f.s1[k][b] + f.s1[k][e]);
                            c.sy[k][i] = f.sy[k][a] + f.sy[k][b] + f.sy[k][d] + f.sy[k][e] + step * (f.s1[k][d] + f.s1[k][e]);
                        }
                    }
                });
            }
        }
        // a square: the cell it starts at and the three after it, each way
        Lattice &q = lat[size_t(L)];
        q.c = c.c;
        q.w = c.w - 3;
        q.h = c.h - 3;
        const size_t squares = size_t(q.w) * q.h;
        q.off.assign(squares, 0.0f);
        std::vector<float> level(squares, 0.0f);
        const double side = 4.0 * c.c, count = side * side, lever = count * (side * side - 1) / 12.0, mid = (side - 1) / 2;
        for (int k = 0; k < K; ++k) {
            q.mid[k].resize(squares);
            q.tx[k].resize(squares);
            q.ty[k].resize(squares);
            shareOut(q.h, [&](int from, int to) {
                for (int sy = from; sy < to; ++sy) {
                    for (int sx = 0; sx < q.w; ++sx) {
                        double a = 0, sq = 0, mx = 0, my = 0;
                        for (int j = 0; j < 4; ++j) {
                            const size_t row = size_t(sy + j) * c.w + sx;
                            for (int i = 0; i < 4; ++i) {
                                const double s1 = c.s1[k][row + i];
                                a += s1;
                                sq += c.s2[k][row + i];
                                // (levered about the square's middle: the cell's own lever, and the cell's corner's)
                                mx += c.sx[k][row + i] + (i * c.c - mid) * s1;
                                my += c.sy[k][row + i] + (j * c.c - mid) * s1;
                            }
                        }
                        const size_t at = size_t(sy) * q.w + sx;
                        const double bx = mx / lever, by = my / lever;
                        q.off[at] += float(sq - a * a / count - bx * mx - by * my);
                        level[at] += float(a / count / K);
                        q.mid[k][at] = float(a / count - (bx + by) * mid);      // the plane at the square's own corner
                        q.tx[k][at] = float(bx);
                        q.ty[k][at] = float(by);
                    }
                }
            });
        }
        const double freedom = K * (count - 3), spread = std::sqrt(2.0 * freedom);
        if (L == 0) {
            // (a ninth of the squares is plenty to go by)
            std::vector<std::pair<float, float>> some;
            for (int sy = 0; sy < q.h; sy += 3) {
                for (int sx = 0; sx < q.w; sx += 3)
                    some.push_back({level[size_t(sy) * q.w + sx], float(q.off[size_t(sy) * q.w + sx] / freedom)});
            }
            std::sort(some.begin(), some.end());
            const int bins = int(std::min<size_t>(32, some.size() / 400));
            const double calmestTenthOfNoise = 1.0 - 1.2816 * std::sqrt(2.0 / freedom);
            for (int b = 0; b < bins; ++b) {
                const size_t from = some.size() * size_t(b) / size_t(bins), to = some.size() * size_t(b + 1) / size_t(bins);
                std::vector<float> left;
                left.reserve(to - from);
                for (size_t i = from; i < to; ++i)
                    left.push_back(some[i].second);
                std::nth_element(left.begin(), left.begin() + left.size() / 10, left.end());
                levelAt.push_back(some[(from + to) / 2].first);
                noiseAt.push_back(float(std::min(1.6, std::max(0.6, left[left.size() / 10] / calmestTenthOfNoise))));
            }
        }
        shareOut(q.h, [&](int from, int to) {
            for (size_t i = size_t(from) * q.w, end = size_t(to) * q.w; i < end; ++i)
                q.off[i] = float((q.off[i] / noiseOf(level[i]) - freedom) / spread);
        });
        // What each cell hears: from every square it is in that stands, that square's plane.
        // Kept as the plane at the cell's own corner, so that the numbers stay small.
        const size_t ncells = size_t(c.w) * c.h;
        q.heard.assign(ncells * 16, 0.0f);
        shareOut(c.h, [&](int from, int to) {
            for (int cy = from; cy < to; ++cy) {
                for (int cx = 0; cx < c.w; ++cx) {
                    float n = 0, v0[K] = {}, vx[K] = {}, vy[K] = {};
                    for (int j = 0; j < 4; ++j) {
                        const int sy = cy - j;
                        if (sy < 0 || sy >= q.h)
                            continue;
                        for (int i = 0; i < 4; ++i) {
                            const int sx = cx - i;
                            if (sx < 0 || sx >= q.w)
                                continue;
                            const size_t at = size_t(sy) * q.w + sx;
                            if (q.off[at] > agree)
                                continue;
                            n += 1;
                            const float dx = float(i * c.c), dy = float(j * c.c);       // the cell's corner from the square's
                            for (int k = 0; k < K; ++k) {
                                v0[k] += q.mid[k][at] + q.tx[k][at] * dx + q.ty[k][at] * dy;
                                vx[k] += q.tx[k][at];
                                vy[k] += q.ty[k][at];
                            }
                        }
                    }
                    float *said = q.heard.data() + (size_t(cy) * c.w + cx) * 16;
                    for (int k = 0; k < K; ++k) {
                        said[k] = v0[k];
                        said[K + k] = vx[k];
                        said[2 * K + k] = vy[k];
                    }
                    said[12] = n;
                }
            }
        });
    }

    // What is small, now that the noise is known.
    {
        const float f3 = K * 8.0f, f5 = K * 24.0f, s3 = std::sqrt(2.0f * f3), s5 = std::sqrt(2.0f * f5);
        shareOut(ph, [&](int from, int to) {
            for (size_t i = size_t(from) * pw, end = size_t(to) * pw; i < end; ++i) {
                const float noise = noiseOf(level5.v[i]);
                small.v[i] = std::max((left3.v[i] / noise - f3) / s3, (left5.v[i] / noise - f5) / s5);
            }
        });
    }

    // What is in focus. One square that is a little off says nothing: noise is a little off
    // half the time. But the squares about a place say it together: where the picture is in
    // focus they are off more often than not, by a little or by a lot, and where it is blurred
    // (or is bare sky, or a wall) they are off as often as noise is and no more. So: how far
    // off the 16-place squares about each place are, on the whole (each counted for no more
    // than 4, so that one hard edge does not speak for a neighbourhood), over some 68 places.
    if (detail && lattices > 1) {
        const Lattice &q = lat[1];
        const int r = 8;
        Grid off(q.w, q.h), across(q.w, q.h), about(q.w, q.h);
        for (size_t i = 0; i < off.v.size(); ++i)
            off.v[i] = std::min(4.0f, std::max(-3.0f, q.off[i]));
        const auto mean = [r](const float *src, int n, int stride, float *dst) {
            double sum = 0;
            int count = 0;
            for (int i = 0; i < std::min(r, n); ++i, ++count)
                sum += src[size_t(i) * stride];
            for (int i = 0; i < n; ++i) {
                if (i + r < n) {
                    sum += src[size_t(i + r) * stride];
                    ++count;
                }
                if (i - r - 1 >= 0) {
                    sum -= src[size_t(i - r - 1) * stride];
                    --count;
                }
                dst[size_t(i) * stride] = float(sum / count);
            }
        };
        for (int y = 0; y < q.h; ++y)
            mean(off.row(y), q.w, 1, across.row(y));
        for (int x = 0; x < q.w; ++x)
            mean(across.v.data() + x, q.h, q.w, about.v.data() + x);
        *detail = Grid(w, h);
        shareOut(h, [&](int from, int to) {
            for (int y = from; y < to; ++y) {
                // (the square whose middle is at this place: a square is four cells, and starts at its first)
                const float fy = std::min(float(q.h - 1), std::max(0.0f, (float(y + pad) + 0.5f) / q.c - 2.0f));
                const int y0 = std::min(q.h - 2, int(fy));
                const float ty = fy - y0;
                const float *a = about.row(y0), *b = about.row(y0 + 1);
                float *dst = detail->row(y);
                for (int x = 0; x < w; ++x) {
                    const float fx = std::min(float(q.w - 1), std::max(0.0f, (float(x + pad) + 0.5f) / q.c - 2.0f));
                    const int x0 = std::min(q.w - 2, int(fx));
                    const float tx = fx - x0;
                    dst[x] = (1 - ty) * ((1 - tx) * a[x0] + tx * a[x0 + 1]) + ty * ((1 - tx) * b[x0] + tx * b[x0 + 1]);
                }
            }
        });
    }

    // Each place: which lattices may speak for it (up to the first whose square about the
    // place says outright that something is there; none, if what is small says so), and what
    // those that may make of it. A square is believed by how many readings it is of.
    Planes out;
    for (int k = 0; k < K; ++k)
        out.p[k] = Grid(w, h);
    Grid den(w, h, 1.0f);
    std::vector<std::vector<double>> counts(static_cast<size_t>(h), std::vector<double>());
    std::vector<double> total(static_cast<size_t>(lattices) + 1, 0.0);
    std::vector<std::vector<double>> perThread;
    std::atomic<int> slot(0);
    perThread.resize(64, std::vector<double>(static_cast<size_t>(lattices) + 1, 0.0));
    shareOut(h, [&](int from, int to) {
        std::vector<double> &mine = perThread[size_t(slot.fetch_add(1)) % perThread.size()];
        for (int y = from; y < to; ++y) {
            const int py = y + pad;
            for (int x = 0; x < w; ++x) {
                const int px = x + pad;
                double acc[K] = {}, weight = 0;
                int best = -1;
                if (small.at(py, px) <= dissent) {
                    for (int L = 0; L < lattices; ++L) {
                        const Lattice &q = lat[size_t(L)];
                        const Cells &c = cells[size_t(L)];
                        // the square whose middle is nearest this place
                        const int ny = std::min(q.h - 1, std::max(0, (py - 2 * c.c + c.c / 2) / c.c));
                        const int nx = std::min(q.w - 1, std::max(0, (px - 2 * c.c + c.c / 2) / c.c));
                        if (q.off[size_t(ny) * q.w + nx] > dissent)
                            break;
                        // (the smallest squares are too few readings to be sure that nothing is there: they are
                        // heard when they say that something is, and do not speak)
                        if (L < speakFrom)
                            continue;
                        // What the four cells about the place hear, each as near as it is: so that what is made
                        // of a place runs evenly into what is made of the next, and no cell's edge shows.
                        const float u = (float(px) + 0.5f) / float(c.c) - 0.5f, v = (float(py) + 0.5f) / float(c.c) - 0.5f;
                        const int cx = std::min(c.w - 2, std::max(0, int(std::floor(u)))), cy = std::min(c.h - 2, std::max(0, int(std::floor(v))));
                        const float fx = std::min(1.0f, std::max(0.0f, u - float(cx))), fy = std::min(1.0f, std::max(0.0f, v - float(cy)));
                        const double believed = 16.0 * c.c * c.c;
                        double heardHere = 0;
                        for (int j = 0; j < 2; ++j) {
                            for (int i = 0; i < 2; ++i) {
                                const float near = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
                                const float *said = q.heard.data() + (size_t(cy + j) * c.w + size_t(cx + i)) * 16;
                                if (near <= 0 || said[12] <= 0)
                                    continue;
                                const double dx = px - (cx + i) * c.c, dy = py - (cy + j) * c.c, share = believed * near;
                                for (int k = 0; k < K; ++k)
                                    acc[k] += share * (double(said[k]) + said[K + k] * dx + said[2 * K + k] * dy);
                                heardHere += share * said[12];
                            }
                        }
                        if (heardHere <= 0)
                            continue;
                        weight += heardHere;
                        best = L;
                    }
                }
                mine[size_t(best + 1)] += 1;
                if (best < 0) {
                    for (int k = 0; k < K; ++k)
                        out.p[k].at(y, x) = Y.p[k].at(y, x);
                    continue;
                }
                for (int k = 0; k < K; ++k)
                    out.p[k].at(y, x) = float(acc[k] / weight);
                const float side = float(4 * cells[size_t(best)].c);
                den.at(y, x) = side * side;
            }
        }
    });
    if (shares) {
        shares->assign(static_cast<size_t>(lattices) + 1, 0.0);
        for (const std::vector<double> &c : perThread) {
            for (size_t i = 0; i < c.size(); ++i)
                (*shares)[i] += c[i] / (double(w) * h);
        }
    }
    if (standIns)
        *standIns = std::move(den);
    return out;
}

}  // namespace bb
