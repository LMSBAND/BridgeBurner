#include "alike.h"

#include <QDateTime>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <atomic>
#include <thread>
#include <vector>

namespace bb {

namespace {

// How far a column's reading may be from another's and still agree (worked out on bursts and
// on photos that are not of the same thing: see tools/alikecheck.cpp).
float g_layoutTol = 0.45f, g_edgesTol = 0.30f, g_toneTol = 0.25f;

// luminance, and two of colour, of a picture made w × h
struct Planes {
    int w = 0, h = 0;
    QVector<float> y, a, b;
};

Planes planesOf(const QImage &picture, int width)
{
    Planes p;
    const QImage small = picture.scaledToWidth(width, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    p.w = small.width();
    p.h = small.height();
    p.y.resize(p.w * p.h);
    p.a.resize(p.w * p.h);
    p.b.resize(p.w * p.h);
    for (int j = 0; j < p.h; ++j) {
        const QRgb *row = reinterpret_cast<const QRgb *>(small.constScanLine(j));
        for (int i = 0; i < p.w; ++i) {
            const float r = qRed(row[i]) / 255.f, g = qGreen(row[i]) / 255.f, bl = qBlue(row[i]) / 255.f;
            const int k = j * p.w + i;
            p.y[k] = 0.299f * r + 0.587f * g + 0.114f * bl;
            p.a[k] = r - g;
            p.b[k] = 0.5f * (r + g) - bl;
        }
    }
    return p;
}

// mean of `plane` over a cols × rows grid of cells
QVector<float> cells(const Planes &p, const QVector<float> &plane, int cols, int rows)
{
    QVector<float> sum(cols * rows, 0.f), count(cols * rows, 0.f);
    for (int j = 0; j < p.h; ++j) {
        const int cj = std::min(rows - 1, j * rows / p.h);
        for (int i = 0; i < p.w; ++i) {
            const int c = cj * cols + std::min(cols - 1, i * cols / p.w);
            sum[c] += plane[j * p.w + i];
            count[c] += 1;
        }
    }
    for (int c = 0; c < sum.size(); ++c)
        sum[c] /= std::max(1.f, count[c]);
    return sum;
}

float percentile(QVector<float> v, double at)
{
    if (v.isEmpty())
        return 0;
    const int k = std::clamp(int(at * (v.size() - 1)), 0, int(v.size()) - 1);
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

// |Laplacian| over tiles of `tile` square: each tile's mean
QVector<float> tileEnergy(const Planes &p, int tile)
{
    QVector<float> out;
    for (int ty = 1; ty + tile < p.h; ty += tile) {
        for (int tx = 1; tx + tile < p.w; tx += tile) {
            double sum = 0;
            for (int j = ty; j < ty + tile; ++j) {
                const float *row = p.y.constData() + j * p.w;
                for (int i = tx; i < tx + tile; ++i)
                    sum += std::abs(4 * row[i] - row[i - 1] - row[i + 1] - row[i - p.w] - row[i + p.w]);
            }
            out.append(float(sum / (tile * tile)));
        }
    }
    return out;
}

}  // namespace

AlikeReading readAlike(const QImage &picture, const QString &name, const QString &taken)
{
    AlikeReading r;
    if (picture.isNull() || picture.width() < 16 || picture.height() < 16)
        return r;
    r.tall = picture.height() > picture.width();
    static const QRegularExpression number("(\\d+)(?!.*\\d)");
    const QRegularExpressionMatch m = number.match(name);
    if (m.hasMatch())
        r.frame = m.captured(1).right(6).toInt();
    const QDateTime when = QDateTime::fromString(taken, "yyyy-MM-dd HH:mm");
    if (when.isValid())
        r.taken = when.toSecsSinceEpoch() / 60;

    // layout: 8 × 6 of light (its own mean and spread taken off: a burst a little brighter is the same burst), 4 × 3 of each colour
    {
        const Planes p = planesOf(picture, 64);
        const QVector<float> light = cells(p, p.y, 8, 6), a = cells(p, p.a, 4, 3), b = cells(p, p.b, 4, 3);
        float mean = 0, spread = 0;
        for (float v : light)
            mean += v;
        mean /= light.size();
        for (float v : light)
            spread += (v - mean) * (v - mean);
        spread = std::sqrt(spread / light.size()) + 0.02f;
        for (int k = 0; k < 48; ++k)
            r.layout[k] = (light[k] - mean) / spread;
        for (int k = 0; k < 12; ++k) {
            r.layout[48 + k] = a[k] * 8;
            r.layout[60 + k] = b[k] * 8;
        }
    }
    // edges: on 4 × 3 cells, how much edge runs each of four ways (all of it adding to one)
    {
        const Planes p = planesOf(picture, 160);
        double total = 0;
        float bins[48] = {};
        for (int j = 1; j + 1 < p.h; ++j) {
            for (int i = 1; i + 1 < p.w; ++i) {
                const float *c = p.y.constData() + j * p.w + i;
                const float gx = c[1] - c[-1], gy = c[p.w] - c[-p.w];
                const float mag = std::sqrt(gx * gx + gy * gy);
                if (mag < 0.02f)
                    continue;
                double angle = std::atan2(gy, gx);
                if (angle < 0)
                    angle += M_PI;
                const int way = std::min(3, int(angle / M_PI * 4));
                const int cell = std::min(2, j * 3 / p.h) * 4 + std::min(3, i * 4 / p.w);
                bins[cell * 4 + way] += mag;
                total += mag;
            }
        }
        for (int k = 0; k < 48; ++k)
            r.edges[k] = total > 0 ? float(bins[k] / total) : 0.f;
    }
    // touch: 16 × 12 patches
    {
        const Planes p = planesOf(picture, 128);
        const QVector<float> light = cells(p, p.y, AlikeReading::Cols, AlikeReading::Rows), a = cells(p, p.a, AlikeReading::Cols, AlikeReading::Rows),
                             b = cells(p, p.b, AlikeReading::Cols, AlikeReading::Rows);
        QVector<float> busy(p.w * p.h, 0.f);
        QVector<float> way[4];
        for (auto &w : way)
            w.fill(0.f, p.w * p.h);
        for (int j = 1; j + 1 < p.h; ++j)
            for (int i = 1; i + 1 < p.w; ++i) {
                const int k = j * p.w + i;
                const float gx = p.y[k + 1] - p.y[k - 1], gy = p.y[k + p.w] - p.y[k - p.w];
                busy[k] = std::abs(gx) + std::abs(gy);
                double angle = std::atan2(gy, gx);
                if (angle < 0)
                    angle += M_PI;
                way[std::min(3, int(angle / M_PI * 4))][k] = std::sqrt(gx * gx + gy * gy);
            }
        const QVector<float> texture = cells(p, busy, AlikeReading::Cols, AlikeReading::Rows);
        QVector<float> ways[4];
        for (int w = 0; w < 4; ++w)
            ways[w] = cells(p, way[w], AlikeReading::Cols, AlikeReading::Rows);
        float mean = 0, spread = 0, tmean = 0;
        for (int k = 0; k < AlikeReading::Cells; ++k) {
            mean += light[k];
            tmean += texture[k];
        }
        mean /= AlikeReading::Cells;
        tmean /= AlikeReading::Cells;
        for (float v : light)
            spread += (v - mean) * (v - mean);
        spread = std::sqrt(spread / AlikeReading::Cells) + 0.02f;
        for (int k = 0; k < AlikeReading::Cells; ++k) {
            r.patch[k][0] = (light[k] - mean) / spread;
            r.patch[k][1] = a[k] * 8;
            r.patch[k][2] = b[k] * 8;
            r.patch[k][3] = texture[k] / (tmean + 0.01f);
            const float all = ways[0][k] + ways[1][k] + ways[2][k] + ways[3][k] + 1e-4f;
            for (int w = 0; w < 4; ++w)
                r.patch[k][4 + w] = ways[w][k] / all;
        }
    }
    // tone
    {
        const Planes p = planesOf(picture, 200);
        for (float v : p.y)
            r.tone[std::clamp(int(v * 16), 0, 15)] += 1.f / p.y.size();
    }
    // sharp: where it is sharpest, at half size (600 across); noise: where it is flattest, at 1200
    {
        const Planes half = planesOf(picture, std::min(600, picture.width()));
        const QVector<float> e = tileEnergy(half, 24);
        r.sharp = percentile(e, 0.97) * 100;
        const Planes whole = planesOf(picture, std::min(1200, picture.width()));
        r.noise = percentile(tileEnergy(whole, 24), 0.10) * 100;
    }
    r.ok = true;
    return r;
}

namespace {

struct Pose { float scale; int dx, dy; };

const QVector<Pose> &poses()
{
    static const QVector<Pose> all = [] {
        QVector<Pose> out;
        for (float scale : {0.85f, 1.0f, 1.18f})
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -3; dx <= 3; ++dx)
                    out.append({scale, dx, dy});
        return out;
    }();
    return all;
}

// the order the patches are touched in: all over the frame, not row by row
const QVector<int> &touches()
{
    static const QVector<int> order = [] {
        QVector<int> out(AlikeReading::Cells);
        for (int k = 0; k < out.size(); ++k)
            out[k] = (k * 73) % AlikeReading::Cells;        // (73 has nothing in common with 192: every patch once)
        return out;
    }();
    return order;
}

// The evidence of the best pose of `a` over `b`.
float touchEvidence(const AlikeReading &a, const AlikeReading &b)
{
    const QVector<Pose> &all = poses();
    const int n = int(all.size());
    std::vector<float> evidence(n, 0.f);
    std::vector<int> made(n, 0);
    std::vector<char> alive(n, 1);
    const float cx = (AlikeReading::Cols - 1) / 2.f, cy = (AlikeReading::Rows - 1) / 2.f;
    int touched = 0;
    for (int at : touches()) {
        const int x = at % AlikeReading::Cols, y = at / AlikeReading::Cols;
        const float *mine = a.patch[at];
        for (int p = 0; p < n; ++p) {
            if (!alive[p])
                continue;
            const Pose &pose = all[p];
            const int bx = int(std::lround(cx + (x - cx) * pose.scale + pose.dx)), by = int(std::lround(cy + (y - cy) * pose.scale + pose.dy));
            if (bx < 0 || by < 0 || bx >= AlikeReading::Cols || by >= AlikeReading::Rows)
                continue;           // (nothing there to touch, in this pose)
            const float *theirs = b.patch[by * AlikeReading::Cols + bx];
            // two senses, as Monty has: the shape (its light and which way its edges run, how busy it is) says
            // whether the touch found what was looked for; the colour, which the stage's lights change from
            // one frame to the next, only adds a little when it agrees too
            const float light = std::abs(mine[0] - theirs[0]), colour = std::abs(mine[1] - theirs[1]) + std::abs(mine[2] - theirs[2]),
                        busy = std::abs(mine[3] - theirs[3]) / (0.5f + std::max(mine[3], theirs[3]));
            float ways = 0;
            for (int w = 4; w < 8; ++w)
                ways += std::abs(mine[w] - theirs[w]);
            const bool flat = mine[3] < 0.4f && theirs[3] < 0.4f;     // (a flat patch has no edges to go by)
            ++made[p];
            if (light < 0.6f && busy < 0.5f && (flat || ways < 0.7f))
                evidence[p] += colour < 0.5f ? 1.f : 0.85f;
            else if (light > 1.3f)
                evidence[p] -= 0.5f;
        }
        // every 32 touches: the poses well behind the best let go of; and the pair, if none keeps up
        if (++touched % 32 == 0) {
            float best = -1e9f;
            for (int p = 0; p < n; ++p)
                if (alive[p] && made[p] > 0)
                    best = std::max(best, evidence[p] / made[p]);
            if (best < 0.25f && touched >= 64)
                return best;
            for (int p = 0; p < n; ++p)
                if (alive[p] && made[p] > 0 && evidence[p] / made[p] < best - 0.2f)
                    alive[p] = 0;
        }
    }
    float best = 0;
    for (int p = 0; p < n; ++p)
        if (alive[p] && made[p] >= AlikeReading::Cells / 2)
            best = std::max(best, evidence[p] / made[p]);
    return best;
}

}  // namespace

AlikeDistances alikeDistances(const AlikeReading &a, const AlikeReading &b)
{
    AlikeDistances d;
    if (!a.ok || !b.ok || a.tall != b.tall)
        return d;
    double s = 0;
    for (int k = 0; k < AlikeReading::Layout; ++k)
        s += double(a.layout[k] - b.layout[k]) * (a.layout[k] - b.layout[k]);
    d.layout = float(std::sqrt(s / AlikeReading::Layout));
    s = 0;
    for (int k = 0; k < AlikeReading::Edges; ++k)
        s += std::abs(a.edges[k] - b.edges[k]);
    d.edges = float(s);
    s = 0;
    for (int k = 0; k < AlikeReading::Tone; ++k)
        s += std::abs(a.tone[k] - b.tone[k]);
    d.tone = float(s);
    d.nearFrame = (a.frame >= 0 && b.frame >= 0 && std::abs(a.frame - b.frame) <= 10)
                  || (a.taken && b.taken && std::abs(a.taken - b.taken) <= 2);
    d.agree = (d.layout < g_layoutTol) + (d.edges < g_edgesTol) + (d.tone < g_toneTol) + d.nearFrame;
    // (touched only where it could be the same: of much the same tone, and, when both say when, within the half hour)
    if (d.tone < 0.5f && !(a.taken && b.taken && std::abs(a.taken - b.taken) > 30))
        d.touch = touchEvidence(a, b);
    return d;
}

bool alike(const AlikeReading &a, const AlikeReading &b)
{
    // the layout always among them; and two more of the other three (the frame or not:
    // the same thing shot again an hour on is as much the same)
    const AlikeDistances d = alikeDistances(a, b);
    // (two dark photos look alike by their light and their tone, whatever is in them: the edges must agree too)
    const bool dark = a.tone[0] + a.tone[1] > 0.6f && b.tone[0] + b.tone[1] > 0.6f;
    if (dark && d.edges >= g_edgesTol)
        return false;
    // the touch: some pose of the one over the other found most of what it looked for, and the edges are not far apart
    if (d.touch >= 0.55f && d.edges < 0.5f)
        return true;
    return d.layout < g_layoutTol && d.agree >= 3;
}

QVector<QVector<int>> alikeSets(const QVector<AlikeReading> &readings)
{
    // whether each pair is alike: worked out once, on every core
    const int n = int(readings.size());
    std::vector<std::vector<int>> near(n);
    {
        std::vector<std::vector<int>> found(n);
        std::atomic<int> next{0};
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < std::max(2u, std::thread::hardware_concurrency()); ++t) {
            pool.emplace_back([&] {
                for (int i; (i = next++) < n;) {
                    if (!readings[i].ok)
                        continue;
                    for (int j = i + 1; j < n; ++j)
                        if (readings[j].ok && alike(readings[i], readings[j]))
                            found[i].push_back(j);
                }
            });
        }
        for (auto &t : pool)
            t.join();
        for (int i = 0; i < n; ++i)
            for (int j : found[i]) {
                near[i].push_back(j);
                near[j].push_back(i);
            }
        for (auto &list : near)
            std::sort(list.begin(), list.end());
    }
    auto isNear = [&](int i, int j) { return std::binary_search(near[i].begin(), near[i].end(), j); };
    QVector<QVector<int>> sets;
    for (int i = 0; i < readings.size(); ++i) {
        if (!readings[i].ok)
            continue;
        int bestSet = -1, bestAgree = 0;
        for (int s = 0; s < sets.size(); ++s) {
            int agree = 0;
            for (int j : sets[s])
                agree += isNear(i, j);
            if (agree * 2 >= sets[s].size() && agree > bestAgree) {
                bestAgree = agree;
                bestSet = s;
            }
        }
        if (bestSet >= 0)
            sets[bestSet].append(i);
        else
            sets.append(QVector<int>{i});
    }
    QVector<QVector<int>> out;
    for (QVector<int> &set : sets) {
        if (set.size() < 2)
            continue;
        // best first: the sharpest, unless one nearly as sharp has a good deal less noise
        float most = 0, least = 1e9f;
        for (int i : set) {
            most = std::max(most, readings[i].sharp);
            least = std::min(least, readings[i].noise);
        }
        auto score = [&](int i) {
            const AlikeReading &r = readings[i];
            return r.sharp / std::max(1e-6f, most) - 0.5f * std::max(0.f, r.noise / std::max(1e-6f, least) - 1.f);
        };
        std::stable_sort(set.begin(), set.end(), [&](int x, int y) { return score(x) > score(y); });
        out.append(set);
    }
    return out;
}

QString whyBest(const QVector<AlikeReading> &readings, const QVector<int> &set)
{
    if (set.size() < 2)
        return QString();
    const AlikeReading &best = readings[set[0]];
    bool sharpest = true, quietest = true;
    for (int k = 1; k < set.size(); ++k) {
        sharpest = sharpest && best.sharp >= readings[set[k]].sharp;
        quietest = quietest && best.noise <= readings[set[k]].noise;
    }
    if (sharpest && quietest)
        return QStringLiteral("sharpest, least noise");
    if (sharpest)
        return QStringLiteral("sharpest");
    if (quietest)
        return QStringLiteral("nearly as sharp, less noise");
    return QStringLiteral("sharp, and not noisy");
}

QByteArray AlikeReading::toBytes() const
{
    return QByteArray(reinterpret_cast<const char *>(this), sizeof(AlikeReading));
}

AlikeReading AlikeReading::fromBytes(const QByteArray &bytes)
{
    AlikeReading r;
    if (bytes.size() == int(sizeof(AlikeReading)))
        std::memcpy(static_cast<void *>(&r), bytes.constData(), sizeof r);
    return r;
}

}  // namespace bb
