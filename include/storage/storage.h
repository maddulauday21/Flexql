#ifndef FLEXQL_STORAGE_H
#define FLEXQL_STORAGE_H

#include "common/types.h"
#include "index/bptree.h"
#include <string>
#include <unordered_map>
#include <shared_mutex>
#include <mutex>
#include <vector>
#include <memory>

namespace flexql {

struct Table {
    TableSchema               schema;
    ColumnStore               columns;    // columnar storage
    BPlusTree                 index;      // B+ tree for primary key range queries
    std::unordered_map<int64_t, size_t> hash_index; // O(1) PK equality lookup
    mutable std::shared_mutex mutex;      // per-table RW lock
};

class StorageEngine {
public:
    StorageEngine() = default;

    /* Create a new table. Returns error string on failure, empty on success. */
    std::string create_table(const TableSchema &schema, bool if_not_exists = false);

    /* Insert a single row. Returns error string on failure, empty on success. */
    std::string insert_row(const std::string &table_name, const std::vector<Value> &values, int64_t ttl_seconds = 0);

    /* Batch insert rows. Returns error string on failure, empty on success. */
    std::string insert_rows_batch(const std::string &table_name, const std::vector<std::vector<Value>> &all_values, int64_t ttl_seconds = 0);

    /* Delete all rows from a table. */
    std::string delete_all_rows(const std::string &table_name);

    /* Delete rows matching a condition. */
    std::string delete_rows(const std::string &table_name, int col_idx, const std::string &op, const std::string &value);

    /* Get a table pointer (for read operations). Returns nullptr if not found. */
    Table* get_table(const std::string &table_name);

    /* Get all table names */
    std::vector<std::string> get_table_names() const;

private:
    std::unordered_map<std::string, std::unique_ptr<Table>> tables_;
    mutable std::shared_mutex tables_mutex_; // protects the map itself

    /* Helper: append typed values to columnar storage */
    void append_row_to_columns(Table *tbl, const std::vector<Value> &values, int64_t expiry);
};

} // namespace flexql

#endif // FLEXQL_STORAGE_H
