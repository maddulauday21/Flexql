#ifndef FLEXQL_CACHE_H
#define FLEXQL_CACHE_H

#include <string>
#include <list>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <array>
#include <mutex>
#include <optional>
#include <functional>

namespace flexql {

/*
 * Sharded LRU Cache for query results.
 *
 * The cache is partitioned into NUM_SHARDS independent shards, each with its
 * own LRU list, lookup map, and mutex. Queries are routed to a shard by hashing
 * the query string. This reduces lock contention from 8 worker threads by ~8×.
 *
 * Each shard maintains a reverse index (table_name → set of cache keys) for
 * O(k) targeted invalidation instead of O(n) full scan on every INSERT.
 */
class QueryCache {
public:
    explicit QueryCache(size_t max_entries = 4096);

    /* Try to get a cached result. Returns nullopt on miss. */
    std::optional<std::string> get(const std::string &query);

    /* Put a result into the cache. */
    void put(const std::string &query, const std::string &result);

    /* Invalidate all entries (called on CREATE TABLE). */
    void invalidate_all();

    /* Invalidate entries for a specific table (called on INSERT/DELETE). */
    void invalidate_table(const std::string &table_name);

    size_t size() const;

private:
    static constexpr size_t NUM_SHARDS = 8;

    using Entry = std::pair<std::string, std::string>; // (query, result)
    using ListIter = std::list<Entry>::iterator;

    struct Shard {
        std::list<Entry> lru_list;
        std::unordered_map<std::string, ListIter> map;
        /* Reverse index: uppercase table name → set of query keys in this shard */
        std::unordered_map<std::string, std::unordered_set<std::string>> table_index;
        mutable std::mutex mutex;
        size_t max_entries = 0;
    };

    std::array<Shard, NUM_SHARDS> shards_;

    size_t shard_for(const std::string &query) const;

    /* Extract table names from a query string (uppercase) */
    static std::vector<std::string> extract_tables(const std::string &query);

    /* Internal: remove a single entry from a shard (caller holds lock) */
    static void remove_entry(Shard &shard, const std::string &key);
};

} // namespace flexql

#endif // FLEXQL_CACHE_H
