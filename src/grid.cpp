#include "grid.h"

#include <algorithm>
#include <atomic>
#include <thread>

namespace bb {

void shareOut(int count, const std::function<void(int from, int to)> &work)
{
    if (count <= 0)
        return;
    const int threads = std::max(1, std::min(int(std::thread::hardware_concurrency()), count));
    if (threads == 1) {
        work(0, count);
        return;
    }
    // Stretches smaller than a thread's share, handed out as each thread asks: some rows take longer than others.
    const int stretch = std::max(1, count / (threads * 4));
    std::atomic<int> next(0);
    const auto take = [&] {
        for (;;) {
            const int from = next.fetch_add(stretch);
            if (from >= count)
                return;
            work(from, std::min(count, from + stretch));
        }
    };
    std::vector<std::thread> others;
    for (int i = 1; i < threads; ++i)
        others.emplace_back(take);
    take();
    for (std::thread &t : others)
        t.join();
}

}  // namespace bb
