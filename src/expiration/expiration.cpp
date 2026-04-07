#include "expiration/expiration.h"
#include <algorithm>

namespace flexql {

ExpirationManager::ExpirationManager(StorageEngine &storage, int sweep_interval_sec)
    : storage_(storage), sweep_interval_sec_(sweep_interval_sec) {}

ExpirationManager::~ExpirationManager() { stop(); }

void ExpirationManager::start() {
    if (running_.load()) return;
    running_.store(true);
    sweep_thread_ = std::thread(&ExpirationManager::sweep_loop, this);
}

void ExpirationManager::stop() {
    running_.store(false);
    if (sweep_thread_.joinable()) sweep_thread_.join();
}

void ExpirationManager::sweep_loop() {
    while (running_.load()) {
        /* Sleep in small increments so stop() is responsive */
        for (int i = 0; i < sweep_interval_sec_ * 10 && running_.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!running_.load()) break;

        auto names = storage_.get_table_names();
        for (const auto &name : names) {
            Table *tbl = storage_.get_table(name);
            if (!tbl) continue;

            std::unique_lock<std::shared_mutex> lock(tbl->mutex);

            auto &cs = tbl->columns;
            auto now = std::chrono::system_clock::now();
            auto epoch = std::chrono::duration_cast<std::chrono::seconds>(
                now.time_since_epoch()).count();

            for (size_t i = 0; i < cs.row_count; ++i) {
                if (cs.deleted[i]) continue;
                if (cs.expiry_times[i] > 0 && epoch >= cs.expiry_times[i]) {
                    cs.deleted[i] = true;
                    cs.live_count--;
                }
            }
        }
    }
}

} // namespace flexql
