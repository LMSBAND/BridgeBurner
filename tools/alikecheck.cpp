// The look-alike reading of a folder of photos, for working out its tolerances by eye.
//   bb-alikecheck <folder> <out> [how many]
// Reads the first N photos (by name) at 1200 across, prints how far each column puts
// neighbouring frames and photos far apart, then the sets found, and makes a sheet of
// each set (best first) in <out>.
#include "alike.h"
#include "config.h"
#include "images.h"
#include "raw.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QPainter>
#include <QRandomGenerator>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>
#include <random>
#include <QSet>

using namespace bb;

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "bb-alikecheck <folder> <out> [how many]\n");
        return 2;
    }
    const QString folder = argv[1], out = argv[2];
    const int most = argc > 3 ? atoi(argv[3]) : 300;
    QDir().mkpath(out);
    QStringList names = QDir(folder).entryList({"*.jpg", "*.JPG", "*.jpeg", "*.arw", "*.ARW", "*.cr2", "*.CR2", "*.nef", "*.dng"}, QDir::Files, QDir::Name);
    names = names.mid(0, most);
    const int n = names.size();
    QVector<AlikeReading> r(n);
    QVector<QImage> small(n);
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < std::max(2u, std::thread::hardware_concurrency()); ++t) {
        pool.emplace_back([&] {
            for (int i; (i = next++) < n;) {
                const QString path = folder + "/" + names[i];
                const QImage picture = loadImage(path, 1200);
                const PhotoFacts facts = isRawExt(extOf(path)) ? rawFacts(path) : jpegFacts(path);
                r[i] = readAlike(picture, names[i], facts.taken);
                small[i] = picture.scaled(240, 240, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
        });
    }
    for (auto &t : pool)
        t.join();

    auto show = [](const char *what, QVector<float> v) {
        std::sort(v.begin(), v.end());
        auto at = [&](double p) { return v.isEmpty() ? 0.f : v[std::min(int(v.size()) - 1, int(p * v.size()))]; };
        std::printf("  %-8s 10%% %.3f  25%% %.3f  50%% %.3f  75%% %.3f  90%% %.3f\n", what, at(.1), at(.25), at(.5), at(.75), at(.9));
    };
    QVector<float> nl, ne, nt, fl, fe, ft;
    for (int i = 0; i + 1 < n; ++i) {
        const AlikeDistances d = alikeDistances(r[i], r[i + 1]);
        if (d.layout < 9) { nl << d.layout; ne << d.edges; nt << d.tone; }
    }
    QRandomGenerator rng(7);
    for (int k = 0; k < 3000 && n > 60; ++k) {
        const int i = rng.bounded(n), j = rng.bounded(n);
        if (std::abs(i - j) < 50)
            continue;
        const AlikeDistances d = alikeDistances(r[i], r[j]);
        if (d.layout < 9) { fl << d.layout; fe << d.edges; ft << d.tone; }
    }
    {
        QVector<float> touchFar;
        QVector<QPair<int, int>> high;
        QRandomGenerator rr(9);
        for (int k = 0; k < 20000; ++k) {
            const int i = rr.bounded(n), j = rr.bounded(n);
            if (i == j) continue;
            const AlikeDistances d = alikeDistances(r[i], r[j]);
            if (d.touch != 0) touchFar << d.touch;
            if (d.touch >= 0.55f && high.size() < 24) high.append({i, j});
        }
        {
            QImage sheet(2 * 250, high.size() * 190, QImage::Format_RGB32);
            sheet.fill(Qt::black);
            QPainter p(&sheet);
            p.setPen(Qt::white);
            for (int k = 0; k < high.size(); ++k) {
                const AlikeDistances d = alikeDistances(r[high[k].first], r[high[k].second]);
                p.drawImage(5, k * 190 + 5, small[high[k].first].scaled(240, 160, Qt::KeepAspectRatio));
                p.drawImage(255, k * 190 + 5, small[high[k].second].scaled(240, 160, Qt::KeepAspectRatio));
                p.drawText(5, k * 190 + 182, QString("L %1  E %2  T %3  agree %4  touch %5").arg(d.layout, 0, 'f', 2).arg(d.edges, 0, 'f', 2).arg(d.tone, 0, 'f', 2).arg(d.agree).arg(d.touch, 0, 'f', 2));
            }
            p.end();
            sheet.save(out + "/high.jpg", "JPG", 85);
        }
        std::printf("random pairs touched: %d of 20000\n", int(touchFar.size()));
        show("touch", touchFar);
        std::sort(touchFar.begin(), touchFar.end());
        for (float t : {0.5f, 0.55f, 0.6f, 0.65f, 0.7f})
            std::printf("  random pairs with touch >= %.2f: %d\n", t, int(touchFar.end() - std::lower_bound(touchFar.begin(), touchFar.end(), t)));
    }
    std::printf("neighbouring frames:\n");
    show("layout", nl); show("edges", ne); show("tone", nt);
    std::printf("photos far apart:\n");
    show("layout", fl); show("edges", fe); show("tone", ft);

    const QVector<QVector<int>> sets = alikeSets(r);
    if (qEnvironmentVariableIsSet("MISSES")) {
        // each photo in no set, beside the photo nearest it by layout: what it was not put with, and why
        QSet<int> inSet;
        for (const auto &s : sets)
            for (int i : s)
                inSet.insert(i);
        QVector<int> alone;
        for (int i = 0; i < n; ++i)
            if (!inSet.contains(i) && r[i].ok)
                alone << i;
        QRandomGenerator pick(11);
        std::shuffle(alone.begin(), alone.end(), std::mt19937(5));
        alone = alone.mid(0, 24);
        QImage sheet(2 * 250, alone.size() * 190, QImage::Format_RGB32);
        sheet.fill(Qt::black);
        QPainter p(&sheet);
        p.setPen(Qt::white);
        for (int k = 0; k < alone.size(); ++k) {
            const int i = alone[k];
            int best = -1;
            float bestD = 1e9f;
            for (int j = 0; j < n; ++j) {
                if (j == i)
                    continue;
                const AlikeDistances d = alikeDistances(r[i], r[j]);
                const float score = d.layout / 0.45f + d.edges / 0.30f + d.tone / 0.25f;
                if (score < bestD) { bestD = score; best = j; }
            }
            const AlikeDistances d = alikeDistances(r[i], r[best]);
            p.drawImage(5, k * 190 + 5, small[i].scaled(240, 160, Qt::KeepAspectRatio));
            p.drawImage(255, k * 190 + 5, small[best].scaled(240, 160, Qt::KeepAspectRatio));
            p.drawText(5, k * 190 + 182, QString("L %1  E %2  T %3  agree %4  touch %5").arg(d.layout, 0, 'f', 2).arg(d.edges, 0, 'f', 2).arg(d.tone, 0, 'f', 2).arg(d.agree).arg(d.touch, 0, 'f', 2));
        }
        p.end();
        sheet.save(out + "/misses.jpg", "JPG", 85);
    }
    int in = 0;
    for (const auto &s : sets)
        in += s.size();
    std::printf("%d sets, %d of %d photos in them\n", int(sets.size()), in, n);
    for (int k = 0; k < sets.size(); ++k) {
        const auto &s = sets[k];
        std::printf("set %d (%s):", k, qPrintable(whyBest(r, s)));
        for (int i : s)
            std::printf(" %s[s%.1f n%.2f]", qPrintable(names[i]), r[i].sharp, r[i].noise);
        std::printf("\n");
        const int cols = std::min(6, int(s.size())), rows = (int(s.size()) + 5) / 6;
        QImage sheet(cols * 250, rows * 270, QImage::Format_RGB32);
        sheet.fill(Qt::black);
        QPainter p(&sheet);
        p.setPen(Qt::white);
        for (int m = 0; m < s.size(); ++m) {
            const int x = (m % 6) * 250, y = (m / 6) * 270;
            p.drawImage(x + 5, y + 5, small[s[m]]);
            p.drawText(x + 5, y + 262, QString("%1%2  s%3 n%4").arg(m == 0 ? "BEST " : "").arg(names[s[m]]).arg(r[s[m]].sharp, 0, 'f', 1).arg(r[s[m]].noise, 0, 'f', 2));
        }
        p.end();
        sheet.save(QString("%1/set%2.jpg").arg(out).arg(k, 3, 10, QChar('0')), "JPG", 85);
    }
    return 0;
}
