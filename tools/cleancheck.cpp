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
#include "sharpen.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <cstdio>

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

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 3) {
        std::printf("bb-cleancheck file.arw folder [a b]\n");
        return 1;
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
