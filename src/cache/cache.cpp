#include "cache/cache.h"
#include <cctype>
#include <algorithm>
#include <sstream>

namespace flexql {

QueryCache::QueryCache(size_t max_entries) {
    size_t per_shard = (max_entries + NUM_SHARDS - 1) / NUM_SHARDS;
    for (auto &s : shards_) s.max_entries = per_shard;
}

size_t QueryCache::shard_for(const std::string &query) const {
    return std::hash<std::string>{}(query) % NUM_SHARDS;
}

/* Extract table names that appear after FROM, JOIN, INTO, TABLE, DELETE FROM.
 * Returns them uppercase for case-insensitive matching. */
std::vector<std::string> QueryCache::extract_tables(const std::string &query) {
    std::vector<std::string> tables;
    std::string upper = query;
    for (auto &c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    /* Simple keyword-following extraction */
    static const std::string markers[] = {"FROM ", "JOIN ", "INTO ", "TABLE "};
    for (const auto &marker : markers) {
        size_t pos = 0;
        while ((pos = upper.find(marker, pos)) != std::string::npos) {
            pos += marker.size();
            /* Skip whitespace */
            while (pos < upper.size() && upper[pos] == ' ') ++pos;
            /* Read identifier */
            size_t start = pos;
            while (pos < upper.size() && (std::isalnum(static_cast<unsigned char>(upper[pos])) || upper[pos] == '_'))
                ++pos;
            if (pos > start) {
                tables.push_back(upper.substr(start, pos - start));
            }
        }
    }
    return tables;
}

void QueryCache::remove_entry(Shard &shard, const std::string &key) {
    auto it = shard.map.find(key);
    if (it == shard.map.end()) return;
    shard.lru_list.erase(it->second);
    shard.map.erase(it);
    /* Note: table_index entries are cleaned lazily (stale keys are harmless) */
}

std::optional<std::string> QueryCache::get(const std::string &query) {
    auto &shard = shards_[shard_for(query)];
    std::lock_guard<std::mutex> lock(shard.mutex);
    auto it = shard.map.find(query);
    if (it == shard.map.end()) return std::nullopt;
    /* Move to front (most recently used) */
    shard.lru_list.splice(shard.lru_list.begin(), shard.lru_list, it->second);
    return it->second->second;
}

void QueryCache::put(const std::string &query, const std::string &result) {
    auto &shard = shards_[shard_for(query)];
    std::lock_guard<std::mutex> lock(shard.mutex);

    auto it = shard.map.find(query);
    if (it != shard.map.end()) {
        it->second->second = result;
        shard.lru_list.splice(shard.lru_list.begin(), shard.lru_list, it->second);
        return;
    }

    if (shard.map.size() >= shard.max_entries) {
        /* Evict LRU (back of list) */
        auto &back_key = shard.lru_list.back().first;
        shard.map.erase(back_key);
        shard.lru_list.pop_back();
    }

    shard.lru_list.emplace_front(query, result);
    shard.map[query] = shard.lru_list.begin();

    /* Register in table reverse index */
    auto tables = extract_tables(query);
    for (const auto &tbl : tables) {
        shard.table_index[tbl].insert(query);
    }
}

void QueryCache::invalidate_all() {
    for (auto &shard : shards_) {
        std::lock_guard<std::mutex> lock(shard.mutex);
        shard.map.clear();
        shard.lru_list.clear();
        shard.table_index.clear();
    }
}

void QueryCache::invalidate_table(const std::string &table_name) {
    std::string upper_table = table_name;
    for (auto &c : upper_table) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    for (auto &shard : shards_) {
        std::lock_guard<std::mutex> lock(shard.mutex);
        auto ti = shard.table_index.find(upper_table);
        if (ti == shard.table_index.end()) continue;

        /* Remove all cache entries associated with this table */
        for (const auto &key : ti->second) {
            auto mi = shard.map.find(key);
            if (mi != shard.map.end()) {
                shard.lru_list.erase(mi->second);
                shard.map.erase(mi);
            }
        }
        shard.table_index.erase(ti);
    }
}

size_t QueryCache::size() const {
    size_t total = 0;
    for (const auto &shard : shards_) {
        std::lock_guard<std::mutex> lock(shard.mutex);
        total += shard.map.size();
    }
    return total;
}

} // namespace flexql
