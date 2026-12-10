// See faces.h.
#include "faces.h"

#include "faces_model.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace bb {

namespace {

const int N = kFacePlaces;              // a face is N x N places
const int Long = 360;                   // the picture's longer side, at the first of the sizes it was learned at
const int Skipped = 5;                  // ...of which the first few are not looked at: a face under a twelfth of the
                                        // picture's longer side is far off, and a cleaning does not show on it
const double Step = 1.189207115;        // each size is this much larger than the one before (four to a doubling)
const int About = N / 2;                // "what is about a place": this far every way

// The grid turned upright (`turn` degrees clockwise).
Grid upright(const Grid &g, int turn)
{
    const bool turned = turn == 90 || turn == 180 || turn == 270, side = turned && turn != 180;
    Grid u(side ? g.h : g.w, side ? g.w : g.h);
    for (int y = 0; y < u.h; ++y) {
        float *dst = u.row(y);
        for (int x = 0; x < u.w; ++x)
            dst[x] = !turned ? g.at(y, x) : turn == 90 ? g.at(g.h - 1 - x, y) : turn == 270 ? g.at(x, g.w - 1 - y) : g.at(g.h - 1 - y, g.w - 1 - x);
    }
    return u;
}

// What the columns read from: the square root of the stabilised light (which is near enough
// how a finished picture's light runs, and that is what the faces were learned from), its
// lightest place 1.
Grid lightOf(const Grid &stabilised)
{
    Grid light(stabilised.w, stabilised.h);
    float most = 1e-6f;
    for (size_t i = 0; i < light.v.size(); ++i) {
        light.v[i] = std::sqrt(std::max(0.0f, stabilised.v[i]));
        most = std::max(most, light.v[i]);
    }
    for (float &v : light.v)
        v /= most;
    return light;
}

// How much a square's N x N places differ from each other, against how much noise alone
// would have them differ.
float overNoise(const Grid &stabilised, float x, float y, float size, float noise)
{
    const float place = size / N;
    double sum = 0, squares = 0;
    int count = 0;
    for (int py = 0; py < N; ++py) {
        for (int px = 0; px < N; ++px) {
            const int x0 = std::max(0, int(x + px * place)), x1 = std::min(stabilised.w, std::max(int(x + (px + 1) * place), int(x + px * place) + 1));
            const int y0 = std::max(0, int(y + py * place)), y1 = std::min(stabilised.h, std::max(int(y + (py + 1) * place), int(y + py * place) + 1));
            if (x1 <= x0 || y1 <= y0)
                continue;
            double total = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const float *row = stabilised.row(yy);
                for (int xx = x0; xx < x1; ++xx)
                    total += row[xx];
            }
            const double mean = total / (double(x1 - x0) * (y1 - y0));
            sum += mean;
            squares += mean * mean;
            ++count;
        }
    }
    if (count < 2 || noise <= 0)
        return 1e9f;
    const double spread = std::sqrt(std::max(0.0, squares / count - (sum / count) * (sum / count)));
    return float(spread / (noise / std::max(1.0f, place)));
}

// One way's worth of making a picture smaller: every new place is the old ones about it,
// weighed by how near they are (and from as far as a new place is wide, so that nothing
// between two new places is passed over).
struct Taps {
    std::vector<int> from;
    std::vector<int> count;
    std::vector<float> weight;
};

Taps tapsFor(int from, int to)
{
    Taps t;
    const double scale = double(from) / to, reach = std::max(1.0, scale);
    for (int i = 0; i < to; ++i) {
        const double mid = (i + 0.5) * scale;
        const int a = std::max(0, int(std::floor(mid - reach))), b = std::min(from - 1, int(std::ceil(mid + reach)));
        const size_t start = t.weight.size();
        double sum = 0;
        for (int j = a; j <= b; ++j) {
            const double w = std::max(0.0, 1.0 - std::abs(j + 0.5 - mid) / reach);
            t.weight.push_back(float(w));
            sum += w;
        }
        for (size_t k = start; k < t.weight.size(); ++k)
            t.weight[k] = float(t.weight[k] / sum);
        t.from.push_back(a);
        t.count.push_back(b - a + 1);
    }
    return t;
}

Grid resized(const Grid &src, int w, int h)
{
    const Taps across = tapsFor(src.w, w), down = tapsFor(src.h, h);
    Grid mid(w, src.h);
    shareOut(src.h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            const float *s = src.row(y);
            float *d = mid.row(y);
            size_t k = 0;       // (the weights lie one new place's after another's)
            for (int x = 0; x < w; ++x) {
                float sum = 0;
                const int a = across.from[size_t(x)], n = across.count[size_t(x)];
                for (int j = 0; j < n; ++j)
                    sum += s[a + j] * across.weight[k + size_t(j)];
                k += size_t(n);
                d[x] = sum;
            }
        }
    });
    Grid out(w, h);
    std::vector<size_t> startOf(static_cast<size_t>(h));
    for (size_t y = 0, k = 0; y < size_t(h); ++y) {
        startOf[y] = k;
        k += size_t(down.count[y]);
    }
    shareOut(h, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            float *d = out.row(y);
            std::fill(d, d + w, 0.0f);
            const int a = down.from[size_t(y)], n = down.count[size_t(y)];
            for (int j = 0; j < n; ++j) {
                const float wgt = down.weight[startOf[size_t(y)] + size_t(j)];
                const float *s = mid.row(a + j);
                for (int x = 0; x < w; ++x)
                    d[x] += wgt * s[x];
            }
        }
    });
    return out;
}

// The mean of the (2r+1) x (2r+1) places about each place; past the picture's edge it is
// taken to go on as its own reflection.
Grid meanAbout(const Grid &a, int r)
{
    const int w = a.w, h = a.h, pw = w + 2 * r + 1, ph = h + 2 * r + 1;
    const auto back = [](int i, int n) { return i < 0 ? -i : i >= n ? 2 * n - 2 - i : i; };
    // (running totals, from the corner: one row and one column of nothing first)
    std::vector<double> total(size_t(pw) * ph, 0.0);
    for (int y = 1; y < ph; ++y) {
        const float *src = a.row(back(y - 1 - r, h));
        double run = 0;
        const double *above = total.data() + size_t(y - 1) * pw;
        double *here = total.data() + size_t(y) * pw;
        for (int x = 1; x < pw; ++x) {
            run += src[back(x - 1 - r, w)];
            here[x] = above[x] + run;
        }
    }
    Grid out(w, h);
    const int n = 2 * r + 1;
    const double each = 1.0 / (double(n) * n);
    for (int y = 0; y < h; ++y) {
        const double *top = total.data() + size_t(y) * pw, *bottom = total.data() + size_t(y + n) * pw;
        float *dst = out.row(y);
        for (int x = 0; x < w; ++x)
            dst[x] = float((bottom[x + n] - top[x + n] - bottom[x] + top[x]) * each);
    }
    return out;
}

Grid squared(const Grid &a)
{
    Grid out(a.w, a.h);
    for (size_t i = 0; i < a.v.size(); ++i)
        out.v[i] = a.v[i] * a.v[i];
    return out;
}

// What the three columns read at every place, as one number a place (the light's step, the
// tilt and the spot run together: there is a weight of evidence for each such number at
// each of a face's places, the three columns' weights added up).
std::vector<std::uint8_t> readings(const Grid &L)
{
    const int w = L.w, h = L.h;
    const size_t n = L.v.size();
    std::vector<std::uint8_t> out(n);
    const Grid mean = meanAbout(L, About), meanOfSquares = meanAbout(squared(L), About);
    const Grid smooth = meanAbout(L, 1), wide = meanAbout(L, 3);
    Grid climb(w, h), spot(w, h);
    std::vector<std::uint8_t> way(n, 0);
    const float eighth = float(M_PI / 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float gx = x > 0 && x < w - 1 ? smooth.at(y, x + 1) - smooth.at(y, x - 1) : 0.0f;
            const float gy = y > 0 && y < h - 1 ? smooth.at(y + 1, x) - smooth.at(y - 1, x) : 0.0f;
            climb.at(y, x) = std::hypot(gx, gy);
            const int d = int(std::lround(std::atan2(gy, gx) / eighth));
            way[size_t(y) * w + x] = std::uint8_t(((d % 8) + 8) % 8);
        }
    }
    for (size_t i = 0; i < n; ++i)
        spot.v[i] = smooth.v[i] - wide.v[i];
    const Grid climbAbout = meanAbout(squared(climb), About), spotAbout = meanAbout(squared(spot), About);
    for (size_t i = 0; i < n; ++i) {
        const float spread = std::sqrt(std::max(meanOfSquares.v[i] - mean.v[i] * mean.v[i], 1e-6f));
        const float z = (L.v[i] - mean.v[i]) / spread;
        const int light = (z >= -1.0f) + (z >= -0.33f) + (z >= 0.33f) + (z >= 1.0f);
        const float climbs = std::sqrt(std::max(climbAbout.v[i], 0.0f)) + 1e-6f;
        const int tilt = climb.v[i] < 0.6f * climbs ? 8 : way[i];
        const float spots = std::sqrt(std::max(spotAbout.v[i], 0.0f)) + 1e-6f;
        const int s = 1 + (spot.v[i] > 0.5f * spots) - (spot.v[i] < -0.5f * spots);
        out[i] = std::uint8_t((light * 9 + tilt) * 3 + s);
    }
    return out;
}

// The three columns' weights for each of a face's places, added up for every run-together reading.
const float *weights()
{
    static std::vector<float> all;
    static std::once_flag once;
    std::call_once(once, [] {
        all.resize(size_t(N) * N * 135);
        for (int p = 0; p < N * N; ++p) {
            for (int light = 0; light < 5; ++light) {
                for (int tilt = 0; tilt < 9; ++tilt) {
                    for (int s = 0; s < 3; ++s)
                        all[size_t(p) * 135 + size_t((light * 9 + tilt) * 3 + s)] = kFaceLight[p][light] + kFaceTilt[p][tilt] + kFaceSpot[p][s];
                }
            }
        }
    });
    return all.data();
}

float overlap(const Face &a, const Face &b)
{
    const float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y), x1 = std::min(a.x + a.size, b.x + b.size), y1 = std::min(a.y + a.size, b.y + b.size);
    const float both = std::max(0.0f, x1 - x0) * std::max(0.0f, y1 - y0);
    return both / (a.size * a.size + b.size * b.size - both + 1e-9f);
}

}  // namespace

Grid faceSight(const Grid &stabilised, int turn, int longSide)
{
    const Grid up = lightOf(upright(stabilised, turn));
    const double by = double(longSide) / std::max(up.w, up.h);
    return resized(up, std::max(1, int(std::lround(up.w * by))), std::max(1, int(std::lround(up.h * by))));
}

std::vector<Face> facesIn(const Grid &stabilised, int turn, float noise)
{
    const Grid &light = stabilised;     // (only its size is asked for under this name)
    std::vector<Face> said;
    if (light.w < 2 * N || light.h < 2 * N)
        return said;
    const Grid upStabilised = upright(stabilised, turn);
    const Grid up = lightOf(upStabilised);
    const float *W = weights();
    const double least = double(Long) / std::max(up.w, up.h);
    std::mutex lock;
    double size = std::pow(Step, Skipped);
    for (;; size *= Step) {
        const int w = int(std::lround(up.w * least / size)), h = int(std::lround(up.h * least / size));
        if (std::min(w, h) < N + 2)
            break;
        const Grid L = (w == up.w && h == up.h) ? up : resized(up, w, h);
        const std::vector<std::uint8_t> read = readings(L);
        const float perPlace = float(up.w) / w;
        shareOut(h - N + 1, [&](int from, int to) {
            std::vector<Face> mine;
            for (int y = from; y < to; ++y) {
                for (int x = 0; x <= w - N; ++x) {
                    float evidence = kFaceBias;
                    const float *wp = W;
                    for (int py = 0; py < N; ++py) {
                        const std::uint8_t *r = read.data() + size_t(y + py) * w + x;
                        for (int px = 0; px < N; ++px, wp += 135)
                            evidence += wp[r[px]];
                    }
                    if (evidence > kFaceHeard) {
                        Face f;
                        f.x = x * perPlace;
                        f.y = y * perPlace;
                        f.size = N * perPlace;
                        f.evidence = evidence;
                        mine.push_back(f);
                    }
                }
            }
            if (!mine.empty()) {
                const std::lock_guard<std::mutex> hold(lock);
                said.insert(said.end(), mine.begin(), mine.end());
            }
        });
    }
    // The squares that say the same face are one face: the best of them, and how many they were.
    std::sort(said.begin(), said.end(), [](const Face &a, const Face &b) {
        return a.evidence != b.evidence ? a.evidence > b.evidence : a.y != b.y ? a.y < b.y : a.x != b.x ? a.x < b.x : a.size < b.size;
    });
    std::vector<Face> faces;
    for (const Face &f : said) {
        bool known = false;
        for (Face &g : faces) {
            if (overlap(f, g) > 0.25f) {
                ++g.agreeing;
                known = true;
                break;
            }
        }
        if (!known) {
            faces.push_back(f);
            faces.back().agreeing = 1;
        }
    }
    // (six times what noise alone makes of a square: a face in any light there is has more to it than that)
    faces.erase(std::remove_if(faces.begin(), faces.end(), [&](const Face &f) {
                    return f.evidence < kFaceEnough || f.agreeing < kFaceAgreeing || overNoise(upStabilised, f.x, f.y, f.size, noise) < 6.0f;
                }), faces.end());
    // back to the picture as it lies
    for (Face &f : faces) {
        const float x = f.x, y = f.y, s = f.size;
        if (turn == 90) {
            f.x = y;
            f.y = light.h - x - s;
        } else if (turn == 270) {
            f.x = light.w - y - s;
            f.y = x;
        } else if (turn == 180) {
            f.x = light.w - x - s;
            f.y = light.h - y - s;
        }
        f.sideways = turn == 90 || turn == 270;
    }
    return faces;
}

Grid faceMask(const std::vector<Face> &faces, int w, int h)
{
    Grid mask(w, h, 0.0f);
    for (const Face &f : faces) {
        // (the square is brow to chin and cheek to cheek: the oval takes in the forehead and the jaw)
        const float across = 0.66f * f.size, down = 0.82f * f.size;
        const float rx = f.sideways ? down : across, ry = f.sideways ? across : down;
        const float cx = f.x + 0.5f * f.size, cy = f.y + 0.5f * f.size;
        const float reach = 1.3f;       // (the soft edge: from the oval out to this many times it)
        const int y0 = std::max(0, int(cy - reach * ry)), y1 = std::min(h - 1, int(cy + reach * ry) + 1);
        const int x0 = std::max(0, int(cx - reach * rx)), x1 = std::min(w - 1, int(cx + reach * rx) + 1);
        for (int y = y0; y <= y1; ++y) {
            float *row = mask.row(y);
            for (int x = x0; x <= x1; ++x) {
                const float dx = (x - cx) / rx, dy = (y - cy) / ry;
                const float t = std::min(1.0f, std::max(0.0f, (reach - std::sqrt(dx * dx + dy * dy)) / (reach - 1.0f)));
                row[x] = std::max(row[x], t * t * (3 - 2 * t));
            }
        }
    }
    return mask;
}

}  // namespace bb
