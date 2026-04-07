#ifndef FLEXQL_THREAD_POOL_H
#define FLEXQL_THREAD_POOL_H

#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <atomic>

namespace flexql {

class ThreadPool {
public:
    explicit ThreadPool(size_t num_threads = 8);
    ~ThreadPool();

    /* Submit a task to the pool. */
    void submit(std::function<void()> task);

    /* Shutdown the pool, finishing pending tasks. */
    void shutdown();

private:
    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<bool> stop_{false};

    void worker_loop();
};

} // namespace flexql

#endif // FLEXQL_THREAD_POOL_H
