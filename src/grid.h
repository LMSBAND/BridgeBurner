// A picture as numbers: one float a place, row after row. And a way to share
// rows of work out among the machine's cores.
#pragma once

#include <cstddef>
#include <functional>
#include <vector>

namespace bb {

struct Grid {
    int w = 0, h = 0;
    std::vector<float> v;

    Grid() = default;
    Grid(int width, int height, float fill = 0) : w(width), h(height), v(size_t(width) * size_t(height), fill) {}
    float *row(int y) { return v.data() + size_t(y) * size_t(w); }
    const float *row(int y) const { return v.data() + size_t(y) * size_t(w); }
    float &at(int y, int x) { return v[size_t(y) * size_t(w) + size_t(x)]; }
    float at(int y, int x) const { return v[size_t(y) * size_t(w) + size_t(x)]; }
    bool isNull() const { return v.empty(); }
    size_t size() const { return v.size(); }
};

// work(from, to) for every stretch of 0..count, on as many threads as the
// machine has cores. Back when all of it is done.
void shareOut(int count, const std::function<void(int from, int to)> &work);

}  // namespace bb
