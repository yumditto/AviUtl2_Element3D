#include "text3d/parallel.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace text3d {

namespace {

// 呼び出し元のほかに動かしている手伝いのスレッドの数 (入れ子の parallel_for も含めた全体)。
// コア数 - 1 までにして、入れ子で呼ばれたときにスレッドを作りすぎない (作れなければその場で順に行う)
std::atomic<unsigned> g_helpers{0};

unsigned reserve_helpers(unsigned wanted, unsigned limit) {
    unsigned got = 0;
    while (got < wanted) {
        unsigned cur = g_helpers.load();
        if (cur >= limit) break;
        if (g_helpers.compare_exchange_weak(cur, cur + 1)) ++got;
    }
    return got;
}

}  // namespace

void parallel_for(std::size_t count, const std::function<void(std::size_t)>& fn) {
    if (count == 0) return;
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const auto wanted = static_cast<unsigned>(std::min<std::size_t>(count, hw) - 1);
    const unsigned helpers = wanted > 0 ? reserve_helpers(wanted, hw - 1) : 0;
    if (helpers == 0) {
        for (std::size_t i = 0; i < count; ++i) fn(i);
        return;
    }
    std::atomic<std::size_t> next{0};
    std::exception_ptr error;
    std::mutex error_mutex;
    const auto work = [&] {
        for (;;) {
            const std::size_t i = next.fetch_add(1);
            if (i >= count) return;
            try {
                fn(i);
            } catch (...) {
                const std::lock_guard lock(error_mutex);
                if (!error) error = std::current_exception();
            }
        }
    };
    std::vector<std::thread> pool;
    pool.reserve(helpers);
    try {
        for (unsigned t = 0; t < helpers; ++t) pool.emplace_back(work);
    } catch (...) {
        // スレッドを作れなければ、作れた分と呼び出し元のスレッドで続ける
    }
    // 作れなかった分の枠は返す
    g_helpers -= helpers - static_cast<unsigned>(pool.size());
    work();
    for (auto& th : pool) th.join();
    g_helpers -= static_cast<unsigned>(pool.size());
    if (error) std::rethrow_exception(error);
}

}  // namespace text3d
