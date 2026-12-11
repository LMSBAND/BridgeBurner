// The cleaning and sharpening, a stage at a time, on a real RAW file: to be
// laid beside what the Python reference (MontySAI/experiments/denoise) makes of
// the same file. Not part of Bridge Burner: built only when asked for
// (cmake --build ... --target bb-cleancheck).
//
//   bb-cleancheck file.arw folder [a b]
//
// Writes into folder, as rows of 32-bit floats: cleaned.f32 (the cleaned
// mosaic), L.f32 (its developed luminance). If the folder holds the
// reference's own L.f32, noise.f32, cost.f32 and level.f32 under ref_, the
// blur is measured from those and sharp.f32 is the sharpening of them. And
// picture.png: all of it, start to finish, as Bridge Burner does it.
// a b: the noise to clean with, in place of what is measured (the reference's).
#include "clean.h"
#include "config.h"
#include "raw.h"
#include "images.h"
#include "faces.h"
#include "sharpen.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <cstdio>
#include <vector>
#include <functional>
#include <cmath>
#include <algorithm>

using namespace bb;

static void write(const QString &path, const Grid &g)
{
    QFile f(path);
    f.open(QIODevice::WriteOnly);
    f.write(reinterpret_cast<const char *>(g.v.data()), qint64(g.v.size() * sizeof(float)));
}

static Grid read(const QString &path, int w, int h)
{
    Grid g(w, h);
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.read(reinterpret_cast<char *>(g.v.data()), qint64(g.v.size() * sizeof(float))) != qint64(g.v.size() * sizeof(float)))
        return Grid();
    return g;
}

// How good a cleaning is, split into what it throws away and what it leaves in
// (MontySAI/experiments/denoise/judge.py, in C++). A clean frame (ISO 100) is
// given the same noise twice over, independently, and cleaned both times.
// Where the two results are wrong in the same way, that is picture thrown
// away; the rest of the error is noise left in. In the noise's own power: 1.00
// is all of it, lower is better. Said for the whole frame, and for where it is
// flat, where there is faint detail, and at edges.
struct Variant {
    const char *name;
    std::function<Planes(const Planes &, const RawFrame &, Grid *)> clean;
};

static std::vector<Variant> variants()
{
    return {
        {"before (squares, turned, walked)", [](const Planes &Y, const RawFrame &f, Grid *den) { return columns(Y, f, den); }},
        {"the surfaces alone", [](const Planes &Y, const RawFrame &, Grid *den) {
             std::vector<double> shares;
             const Planes E = surfaces(Y, den, 3, 1.5, 6.0, &shares);
             if (den) {
                 std::printf("      (places no square spoke for, then 8, 16, 32 a side:");
                 for (double s : shares)
                     std::printf(" %.1f%%", 100 * s);
                 std::printf(")\n");
             }
             return E;
         }},
        {"quick", [](const Planes &Y, const RawFrame &f, Grid *den) { return columnsQuick(Y, f, den); }},
        {"quick, nothing held back", [](const Planes &Y, const RawFrame &f, Grid *den) { return columnsQuick(Y, f, den, 1024, 10, 1.5, 4, 20, 1.5, 200, 0.0); }},
        {"quick, plenty 128", [](const Planes &Y, const RawFrame &f, Grid *den) { return columnsQuick(Y, f, den, 1024, 10, 1.5, 4, 20, 1.5, 128); }},
    };
}

static int judge(const QString &path, const QStringList &only, double dim = 1)
{
    const double A = 23.5, B = 900.0, ownA = 0.23;      // the A9's noise at ISO 12800, and at ISO 100
    RawFile file(path);
    if (!file.isOpen()) {
        std::printf("%s\n", qPrintable(file.error()));
        return 1;
    }
    const RawFrame &frame = file.frame();
    Grid clean = mosaicOf(frame);
    // dim: the same scene with that much less light on it (a dark, underexposed frame): its detail is
    // then faint beside the noise, which is where a cleaning that only looks good on bright frames shows.
    for (float &v : clean.v)
        v /= float(dim);
    const NoiseModel put{A, B};
    const Grid n1 = renoised(clean, put, 1), n2 = renoised(clean, put, 2);
    const NoiseModel noise = measureNoise(planesOf(n1, frame), whiteOf(frame));
    const Planes T = stabilised(planesOf(clean, frame), noise);
    const Planes Y1 = stabilised(planesOf(n1, frame), noise), Y2 = stabilised(planesOf(n2, frame), noise);
    const int w = T.p[0].w, h = T.p[0].h, m = 32;
    const double own = ownA / A;
    // how busy the picture is at each place: the truth's own spread over five by five
    Grid busy[4];
    for (int k = 0; k < 4; ++k) {
        Grid sq(w, h);
        for (size_t i = 0; i < sq.v.size(); ++i)
            sq.v[i] = T.p[k].v[i] * T.p[k].v[i];
        const Grid mean = boxMean(T.p[k], 2), meanSq = boxMean(sq, 2);
        busy[k] = Grid(w, h);
        for (size_t i = 0; i < sq.v.size(); ++i)
            busy[k].v[i] = std::sqrt(std::max(meanSq.v[i] - mean.v[i] * mean.v[i], 0.0f));
    }
    std::printf("%s  %dx%d places a colour%s, noise put on a=%.1f b=%.0f, measured a=%.2f b=%.1f\n", qPrintable(QFileInfo(path).fileName()), w, h,
                dim != 1 ? qPrintable(QStringLiteral(", 1/%1 of the light").arg(dim)) : "", A, B, noise.a, noise.b);
    // blotch: the noise left in as it is over 8 x 8 places at a time, in the units of noise left in place by
    // place: as much as "left in" if what is left is fine grain, more if it lies in blotches.
    std::printf("%-34s %7s %7s %7s %7s | flat %7s %6s | faint %7s %6s | edges %7s %6s %6s | %6s\n", "", "error", "thrown", "left in", "blotch", "thrown",
                "left", "thrown", "left", "thrown", "left", "stand", "secs");
    for (const Variant &v : variants()) {
        bool wanted = only.isEmpty();
        for (const QString &o : only)
            wanted = wanted || QString::fromLatin1(v.name).contains(o);
        if (!wanted)
            continue;
        QElapsedTimer t;
        t.start();
        Grid den;
        const Planes E1 = v.clean(Y1, frame, &den), E2 = v.clean(Y2, frame, nullptr);
        const double secs = t.elapsed() / 2000.0;
        // [0] all of it, [1] flat, [2] faint, [3] edges: the sums of e1 e1, e1 e2, and how many
        double s11[4] = {}, s12[4] = {}, n[4] = {};
        std::vector<float> standAtEdges;
        for (int k = 0; k < 4; ++k) {
            for (int y = m; y < h - m; ++y) {
                for (int x = m; x < w - m; ++x) {
                    const double e1 = double(E1.p[k].at(y, x)) - T.p[k].at(y, x), e2 = double(E2.p[k].at(y, x)) - T.p[k].at(y, x);
                    const float b = busy[k].at(y, x);
                    const int which = b < 0.2f ? 1 : b >= 1.6f ? 3 : b < 0.8f ? 2 : 0;
                    s11[0] += e1 * e1; s12[0] += e1 * e2; n[0] += 1;
                    if (which) {
                        s11[which] += e1 * e1; s12[which] += e1 * e2; n[which] += 1;
                    }
                    if (which == 3 && !den.isNull())
                        standAtEdges.push_back(den.at(y, x));
                }
            }
        }
        // the noise left in, in blotches: (e1 - e2) / sqrt 2 is one draw of it; its mean over 8 x 8, squared, times 64
        double blotch = 0;
        {
            double sum = 0, count = 0;
            for (int k = 0; k < 4; ++k) {
                for (int y = m; y + 8 <= h - m; y += 8) {
                    for (int x = m; x + 8 <= w - m; x += 8) {
                        double a = 0;
                        for (int j = 0; j < 8; ++j) {
                            for (int i = 0; i < 8; ++i)
                                a += double(E1.p[k].at(y + j, x + i)) - E2.p[k].at(y + j, x + i);
                        }
                        sum += a * a / 64.0 / 2.0;
                        count += 1;
                    }
                }
            }
            blotch = sum / count;
        }
        double thrown[4], left[4], error = s11[0] / n[0];
        for (int i = 0; i < 4; ++i) {
            const double all = n[i] > 0 ? s11[i] / n[i] : 0, cross = n[i] > 0 ? s12[i] / n[i] : 0;
            thrown[i] = std::max(cross - own, 0.0);
            left[i] = all - cross;
        }
        float stand = 0;
        if (!standAtEdges.empty()) {
            std::nth_element(standAtEdges.begin(), standAtEdges.begin() + standAtEdges.size() / 2, standAtEdges.end());
            stand = standAtEdges[standAtEdges.size() / 2];
        }
        std::printf("%-34s %7.4f %7.4f %7.4f %7.4f |      %7.4f %6.4f |       %7.4f %6.4f |       %7.4f %6.4f %6.0f | %6.2f\n", v.name, error, thrown[0], left[0],
                    blotch, thrown[1], left[1], thrown[2], left[2], thrown[3], left[3], stand, secs);
        std::fflush(stdout);
    }
    return 0;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 3) {
        std::printf("bb-cleancheck file.arw folder [a b]\n");
        return 1;
    }
    // bb-cleancheck --judge clean.arw [variant...]: how good and how quick each way of cleaning is (see judge())
    if (QString::fromLocal8Bit(argv[1]) == "--judge") {
        QStringList only;
        double dim = 1;
        for (int i = 3; i < argc; ++i) {
            const QString a = QString::fromLocal8Bit(argv[i]);
            if (a.startsWith("dim="))
                dim = a.mid(4).toDouble();
            else
                only << a;
        }
        return judge(QString::fromLocal8Bit(argv[2]), only, dim);
    }
    // bb-cleancheck --sight dir file.arw...: each file as the face finder looks at it, 800 places along, as dir/<name>.png (16 bits)
    if (QString::fromLocal8Bit(argv[1]) == "--sight" && argc > 3) {
        for (int i = 3; i < argc; ++i) {
            const QString out = QString::fromLocal8Bit(argv[2]) + "/" + QFileInfo(QString::fromLocal8Bit(argv[i])).completeBaseName() + ".png";
            if (QFile::exists(out))
                continue;
            RawFile file(QString::fromLocal8Bit(argv[i]));
            if (!file.isOpen())
                continue;
            const Planes planes = planesOf(mosaicOf(file.frame()), file.frame());
            const Planes Y = stabilised(planes, measureNoise(planes, whiteOf(file.frame())));
            Grid light(Y.p[0].w, Y.p[0].h);
            for (size_t k = 0; k < light.v.size(); ++k)
                light.v[k] = 0.25f * (Y.p[0].v[k] + Y.p[1].v[k] + Y.p[2].v[k] + Y.p[3].v[k]);
            const Grid seen = faceSight(light, file.frame().turn, 800);
            QImage image(seen.w, seen.h, QImage::Format_Grayscale16);
            for (int y = 0; y < seen.h; ++y) {
                quint16 *line = reinterpret_cast<quint16 *>(image.scanLine(y));
                for (int x = 0; x < seen.w; ++x)
                    line[x] = quint16(std::min(65535.0f, std::max(0.0f, seen.at(y, x) * 65535.0f)));
            }
            image.save(out);
        }
        return 0;
    }
    // bb-cleancheck --faces file.arw...: the faces found in each (as the sensor has it: x y size evidence agreeing, of w h, turned)
    if (QString::fromLocal8Bit(argv[1]) == "--faces" && argc > 2) {
        for (int i = 2; i < argc; ++i) {
            RawFile file(QString::fromLocal8Bit(argv[i]));
            if (!file.isOpen())
                continue;
            const Grid mosaic = mosaicOf(file.frame());
            const Planes planes = planesOf(mosaic, file.frame());
            const NoiseModel noise = measureNoise(planes, whiteOf(file.frame()));
            const Planes Y = stabilised(planes, noise);
            Grid light(Y.p[0].w, Y.p[0].h);
            for (size_t k = 0; k < light.v.size(); ++k)
                light.v[k] = 0.25f * (Y.p[0].v[k] + Y.p[1].v[k] + Y.p[2].v[k] + Y.p[3].v[k]);
            QElapsedTimer timer;
            timer.start();
            const std::vector<Face> faces = facesIn(light, file.frame().turn);
            std::printf("%s %d %d %d %lld ms", argv[i], light.w, light.h, file.frame().turn, static_cast<long long>(timer.elapsed()));
            for (const Face &f : faces)
                std::printf(" | %.0f %.0f %.0f %.2f %d", f.x, f.y, f.size, f.evidence, f.agreeing);
            std::printf("\n");
        }
        return 0;
    }
    // bb-cleancheck --mosaic file.arw out.f32: the file's mosaic cleaned as the app cleans it (black taken off, as floats), and how long that took
    if (QString::fromLocal8Bit(argv[1]) == "--mosaic" && argc > 3) {
        RawFile file(QString::fromLocal8Bit(argv[2]));
        if (!file.isOpen())
            return 1;
        const Grid mosaic = mosaicOf(file.frame());
        QElapsedTimer t;
        t.start();
        const NoiseModel noise = measureNoise(planesOf(mosaic, file.frame()), whiteOf(file.frame()));
        const Grid cleaned = cleanedMosaic(mosaic, file.frame(), noise);
        std::printf("cleaned %dx%d with a=%.4f b=%.2f in %.2f s\n", cleaned.w, cleaned.h, noise.a, noise.b, t.elapsed() / 1000.0);
        QFile out(QString::fromLocal8Bit(argv[3]));
        if (!out.open(QIODevice::WriteOnly))
            return 1;
        out.write(reinterpret_cast<const char *>(cleaned.v.data()), qint64(cleaned.v.size() * sizeof(float)));
        return 0;
    }
    // bb-cleancheck --who file.arw out.png: which way each place was cleaned (as the sensor has it):
    // blue where the surfaces had enough to go on, orange where the look-alikes were sent for
    if (QString::fromLocal8Bit(argv[1]) == "--who" && argc > 3) {
        RawFile file(QString::fromLocal8Bit(argv[2]));
        if (!file.isOpen())
            return 1;
        const Planes planes = planesOf(mosaicOf(file.frame()), file.frame());
        const Planes Y = stabilised(planes, measureNoise(planes, whiteOf(file.frame())));
        Grid den;
        std::vector<double> shares;
        surfaces(Y, &den, 4, 1.5, 6.0, &shares, 1);
        QImage map(den.w, den.h, QImage::Format_RGB888);
        size_t enough = 0;
        for (int y = 0; y < den.h; ++y) {
            uchar *line = map.scanLine(y);
            for (int x = 0; x < den.w; ++x) {
                const bool surface = den.at(y, x) >= 1024;
                enough += surface;
                line[3 * x] = surface ? 0x25 : 0xf4;
                line[3 * x + 1] = surface ? 0x7d : 0x72;
                line[3 * x + 2] = surface ? 0xe0 : 0x30;
            }
        }
        std::printf("surfaces had enough at %.1f%% of places; shares:", 100.0 * double(enough) / double(den.v.size()));
        for (double v : shares)
            std::printf(" %.3f", v);
        std::printf("\n");
        return map.save(QString::fromLocal8Bit(argv[3])) ? 0 : 1;
    }
    // bb-cleancheck --facts file...: what each file says of how it was taken, as the lightbox says it
    if (QString::fromLocal8Bit(argv[1]) == "--facts" && argc > 2) {
        for (int i = 2; i < argc; ++i) {
            const QString file = QString::fromLocal8Bit(argv[i]);
            std::printf("%s\n", qPrintable(factsLine(isRawExt(extOf(file)) ? rawFacts(file) : jpegFacts(file), QFileInfo(file).size())));
        }
        return 0;
    }
    // bb-cleancheck --preview file out.png [bound]: the picture the app shows of a file
    if (QString::fromLocal8Bit(argv[1]) == "--preview" && argc > 3) {
        QElapsedTimer t;
        t.start();
        const QImage image = loadImage(QString::fromLocal8Bit(argv[2]), argc > 4 ? atoi(argv[4]) : 0);
        std::printf("%s: %dx%d in %lld ms\n", argv[2], image.width(), image.height(), static_cast<long long>(t.elapsed()));
        return image.isNull() ? 1 : (image.save(QString::fromLocal8Bit(argv[3])) ? 0 : 1);
    }
    // bb-cleancheck --focus file.arw out.png: where the cleaning goes easy (white: as easy as it goes), as the sensor has it
    if (QString::fromLocal8Bit(argv[1]) == "--focus" && argc > 3) {
        RawFile file(QString::fromLocal8Bit(argv[2]));
        if (!file.isOpen())
            return 1;
        const Grid mosaic = mosaicOf(file.frame());
        const NoiseModel noise = measureNoise(planesOf(mosaic, file.frame()), whiteOf(file.frame()));
        Grid left;
        cleanedMosaic(mosaic, file.frame(), noise, nullptr, &left);
        QImage map(left.w, left.h, QImage::Format_Grayscale8);
        for (int y = 0; y < left.h; ++y) {
            for (int x = 0; x < left.w; ++x)
                map.scanLine(y)[x] = uchar(std::min(255.0f, left.at(y, x) / 0.3f * 255.0f));
        }
        return map.save(QString::fromLocal8Bit(argv[3])) ? 0 : 1;
    }
    // bb-cleancheck --plain file.arw out.png: the file developed as it is, neither cleaned nor sharpened
    if (QString::fromLocal8Bit(argv[1]) == "--plain" && argc > 3) {
        const CleanedLight light = plainLight(QString::fromLocal8Bit(argv[2]));
        if (light.isNull()) {
            std::printf("%s\n", qPrintable(light.error));
            return 1;
        }
        // (a Look may be given, as the project keeps it: '{"film": 0.7}')
        const Look look = argc > 4 ? Look::fromJson(QJsonDocument::fromJson(argv[4]).object()) : Look();
        return developed(light.srgb, light.frame, light.gain, look).save(QString::fromLocal8Bit(argv[3])) ? 0 : 1;
    }
    // bb-cleancheck --picture file.arw out.png: the file cleaned, sharpened and developed, start to finish
    if (QString::fromLocal8Bit(argv[1]) == "--picture" && argc > 3) {
        const Cleaned all = cleanPicture(QString::fromLocal8Bit(argv[2]));
        if (all.picture.isNull()) {
            std::printf("%s\n", qPrintable(all.error));
            return 1;
        }
        std::printf("blur %.2f from %d edges\n", all.blur, all.edges);
        return all.picture.save(QString::fromLocal8Bit(argv[3])) ? 0 : 1;
    }
    // bb-cleancheck --time file.arw: one cleaning, and how long each stage of it took
    if (QString::fromLocal8Bit(argv[1]) == "--time") {
        qputenv("BB_CLEAN_TIMES", "1");
        QElapsedTimer whole;
        whole.start();
        const CleanedLight light = cleanLight(QString::fromLocal8Bit(argv[2]));
        std::fprintf(stderr, "  %-46s %7.2f s\n", "ALL OF IT", whole.elapsed() / 1000.0);
        if (light.isNull()) {
            std::printf("%s\n", qPrintable(light.error));
            return 1;
        }
        std::printf("%dx%d, noise a=%.4f b=%.2f, blur %.2f from %d edges\n", light.srgb[0].w, light.srgb[0].h, light.noise.a, light.noise.b,
                    light.blur, light.edges);
        return 0;
    }
    const QString path = QString::fromLocal8Bit(argv[1]), dir = QString::fromLocal8Bit(argv[2]);
    QElapsedTimer t;
    t.start();
    RawFile file(path);
    if (!file.isOpen()) {
        std::printf("%s\n", qPrintable(file.error()));
        return 1;
    }
    const RawFrame &frame = file.frame();
    const Grid mosaic = mosaicOf(frame);
    NoiseModel noise = measureNoise(planesOf(mosaic, frame), whiteOf(frame));
    std::printf("measured: a=%.4f b=%.2f   [%.1fs]\n", noise.a, noise.b, t.restart() / 1000.0);
    if (argc > 4) {
        noise.a = atof(argv[3]);
        noise.b = atof(argv[4]);
    }
    const Grid cleaned = cleanedMosaic(mosaic, frame, noise);
    std::printf("cleaned with a=%.4f b=%.2f   [%.1fs]\n", noise.a, noise.b, t.restart() / 1000.0);
    write(dir + "/cleaned.f32", cleaned);
    Grid rgb[3];
    file.linear(&cleaned, rgb);
    Grid L(rgb[0].w, rgb[0].h);
    for (size_t i = 0; i < L.v.size(); ++i)
        L.v[i] = 0.25f * rgb[0].v[i] + 0.5f * rgb[1].v[i] + 0.25f * rgb[2].v[i];
    write(dir + "/L.f32", L);
    std::printf("developed   [%.1fs]\n", t.restart() / 1000.0);

    const Grid refL = read(dir + "/ref_L.f32", L.w, L.h), refNoise = read(dir + "/ref_noise.f32", L.w, L.h),
               refCost = read(dir + "/ref_cost.f32", L.w, L.h), refLevel = read(dir + "/ref_level.f32", L.w, L.h);
    if (!refL.isNull() && !refNoise.isNull() && !refCost.isNull() && !refLevel.isNull()) {
        int edges = 0;
        const double blur = blurOf(refL, refLevel, &edges);
        std::printf("the reference's picture: blur %.2f from %d edges   [%.1fs]\n", blur, edges, t.restart() / 1000.0);
        write(dir + "/sharp.f32", sharpened(refL, blur, {&refNoise, &refCost}));
        std::printf("sharpened   [%.1fs]\n", t.restart() / 1000.0);
    }

    // kept, and read back: how large the kept cleaning is, and how long the reading takes
    {
        const CleanedLight fresh = cleanLight(path, Brightness::Camera, {}, nullptr, dir);
        const double took = t.restart() / 1000.0;
        const CleanedLight back = keptLight(path, dir);
        std::printf("kept: %.1f MB (cleaned in %.1fs), read back in %.1fs, the same picture: %s\n", QFileInfo(keptCleaningPath(path, dir)).size() / 1e6, took,
                    t.restart() / 1000.0, developed(back.srgb, back.frame, back.gain, Look()) == developed(fresh.srgb, fresh.frame, fresh.gain, Look()) ? "yes" : "NO");
    }

    const Cleaned all = cleanPicture(path);
    if (all.picture.isNull()) {
        std::printf("start to finish: %s\n", qPrintable(all.error));
        return 1;
    }
    all.picture.save(dir + "/picture.png");
    std::printf("start to finish: a=%.4f b=%.2f, blur %.2f from %d edges, %dx%d   [%.1fs]\n", all.noise.a, all.noise.b, all.blur, all.edges,
                all.picture.width(), all.picture.height(), t.restart() / 1000.0);
    return 0;
}
