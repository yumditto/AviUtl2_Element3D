#include "text3d/parallel.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace text3d {

namespace {

// parallel_for 1 回分。呼び出し元のスタックに置く (手伝いが全員抜けるまで、呼び出し元は戻らない)
struct Job {
    std::size_t count = 0;
    const std::function<void(std::size_t)>* fn = nullptr;
    std::atomic<std::size_t> next{0};
    std::mutex error_mutex;
    std::exception_ptr error;
    // ここから下は Pool::mutex の中だけで触る
    unsigned seats = 0;   // あと何人の手伝いを受け入れるか (0 なら列に無い)
    unsigned active = 0;  // 今手伝っているスレッドの数
    std::condition_variable left;

    void work() {
        for (;;) {
            const std::size_t i = next.fetch_add(1);
            if (i >= count) return;
            try {
                (*fn)(i);
            } catch (...) {
                const std::lock_guard lock(error_mutex);
                if (!error) error = std::current_exception();
            }
        }
    }
};

// 手伝いのスレッドの置き場。作ったスレッドは次の parallel_for でも使う。
// 本体 (AviUtl2) の中では、スレッドを 1 本作って終わらせるのに 1.7 ms 掛かることがあり (実機の記録、12/23)、
// 呼ぶたびに作ると、毎フレームの処理が数十 ms 重くなるため
struct Pool {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Job*> queue;            // 手伝いを待っている仕事 (seats > 0 のもの)
    std::vector<std::thread> threads;  // コア数 - 1 まで (呼び出し元と合わせてコア数)
    unsigned busy = 0;
    bool closed = false;

    void run() {
        std::unique_lock lock(mutex);
        for (;;) {
            wake.wait(lock, [this] { return closed || !queue.empty(); });
            if (closed) return;
            Job& job = *queue.front();
            if (--job.seats == 0) queue.pop_front();
            ++job.active;
            ++busy;
            lock.unlock();
            job.work();
            lock.lock();
            --busy;
            if (--job.active == 0) job.left.notify_one();  // ロックの中で知らせる (この後 job は消えてよい)
        }
    }

    // 列にある席の数だけ手の空いたスレッドがあるように増やす (mutex の中で呼ぶ)
    void grow(unsigned limit) {
        std::size_t wanted = busy;
        for (const Job* job : queue) wanted += job->seats;
        wanted = std::min<std::size_t>(wanted, limit);
        try {
            while (threads.size() < wanted) threads.emplace_back([this] { run(); });
        } catch (...) {
            // スレッドを作れなければ、今あるスレッドと呼び出し元だけで行う
        }
    }
};

// 終わりに片付けない (静的な物の後始末の中でスレッドを待つと、DLL を外すときに止まるため)。片付けは parallel_shutdown
Pool& pool() {
    static Pool* const p = new Pool;
    return *p;
}

}  // namespace

void parallel_for(std::size_t count, const std::function<void(std::size_t)>& fn) {
    if (count == 0) return;
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const auto helpers = static_cast<unsigned>(std::min<std::size_t>(count, hw) - 1);
    if (helpers == 0) {
        for (std::size_t i = 0; i < count; ++i) fn(i);
        return;
    }
    Pool& p = pool();
    Job job;
    job.count = count;
    job.fn = &fn;
    {
        const std::lock_guard lock(p.mutex);
        if (!p.closed) {
            job.seats = helpers;
            p.queue.push_back(&job);
            p.grow(hw - 1);
        }
    }
    if (helpers == 1) {
        p.wake.notify_one();
    } else {
        p.wake.notify_all();
    }
    job.work();
    {
        // まだ来ていない手伝いは待たない (列から外す)。来ている分は、最後の仕事が終わるまで待つ
        std::unique_lock lock(p.mutex);
        if (job.seats > 0) std::erase(p.queue, &job);
        job.left.wait(lock, [&job] { return job.active == 0; });
    }
    if (job.error) std::rethrow_exception(job.error);
}

void parallel_shutdown() {
    Pool& p = pool();
    std::vector<std::thread> threads;
    {
        const std::lock_guard lock(p.mutex);
        p.closed = true;
        threads.swap(p.threads);
    }
    p.wake.notify_all();
    for (std::thread& t : threads) t.join();
}

}  // namespace text3d
