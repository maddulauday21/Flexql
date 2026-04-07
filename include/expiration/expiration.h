#ifndef FLEXQL_EXPIRATION_H
#define FLEXQL_EXPIRATION_H

#include "storage/storage.h"
#include <thread>
#include <atomic>

namespace flexql {

/*
 * Background expiration manager.
 * Periodically sweeps tables to remove expired rows.
 */
class ExpirationManager {
public:
    explicit ExpirationManager(StorageEngine &storage, int sweep_interval_sec = 60);
    ~ExpirationManager();

    void start();
    void stop();

private:
    StorageEngine &storage_;
    int sweep_interval_sec_;
    std::atomic<bool> running_{false};
    std::thread sweep_thread_;

    void sweep_loop();
};

} // namespace flexql

#endif // FLEXQL_EXPIRATION_H
