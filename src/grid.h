// A picture as numbers: one float a place, row after row. And a way to share
// rows of work out among the machine's cores.
#pragma once

#include <algorithm>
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

// A place past either end of a row of n, reflected back in: (d c b | a b c d | c b a).
inline int mirroredOnce(int i, int n)
{
    if (n == 1)
        return 0;
    while (i < 0 || i >= n)
        i = i < 0 ? -i : 2 * (n - 1) - i;
    return i;
}

// The q-th quantile of readings already in order, as numpy has it: between the two either side.
template <class Readings>
double quantileOfSorted(const Readings &sorted, double q)
{
    const double at = q * double(sorted.size() - 1);
    const size_t lo = size_t(at), hi = std::min(lo + 1, size_t(sorted.size()) - 1);
    return sorted[lo] + (at - double(lo)) * (double(sorted[hi]) - double(sorted[lo]));
}

// ...and the reading nearest it, of readings in any order (put partly in order; 0 when there are none).
template <class Readings>
auto nearestQuantile(Readings &v, double q) -> typename Readings::value_type
{
    if (v.empty())
        return 0;
    const size_t at = std::min(size_t(v.size()) - 1, size_t(q * double(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + long(at), v.end());
    return v[at];
}

}  // namespace bb
