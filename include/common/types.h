#ifndef FLEXQL_TYPES_H
#define FLEXQL_TYPES_H

#include <string>
#include <vector>
#include <variant>
#include <cstdint>
#include <chrono>
#include <unordered_map>
#include <mutex>
#include <optional>

namespace flexql {

/* Supported column types */
enum class ColumnType {
    INT,
    DECIMAL,
    VARCHAR,
    DATETIME,
    TEXT        // alias used in examples
};

/* Column definition */
struct ColumnDef {
    std::string name;
    ColumnType  type;
    bool        primary_key = false;
    bool        not_null    = false;
};

/* A single value in a row (used for API compat, NOT on hot path) */
using Value = std::variant<std::monostate, int64_t, double, std::string>;

/* A row is a vector of values + an expiry timestamp (legacy, kept for API compat) */
struct Row {
    std::vector<Value> values;
    int64_t            expiry_time = 0;  // unix timestamp, 0 = no expiry

    bool is_expired() const {
        if (expiry_time == 0) return false;
        auto now = std::chrono::system_clock::now();
        auto epoch = std::chrono::duration_cast<std::chrono::seconds>(
            now.time_since_epoch()).count();
        return epoch >= expiry_time;
    }
};

/* Table schema */
struct TableSchema {
    std::string            table_name;
    std::vector<ColumnDef> columns;
    int                    primary_key_index = -1; // index into columns

    int find_column(const std::string &name) const {
        for (size_t i = 0; i < columns.size(); i++) {
            if (columns[i].name == name) return static_cast<int>(i);
        }
        return -1;
    }
};

/* ================================================================== */
/*  String interning pool                                             */
/* ================================================================== */

class StringPool {
public:
    /* Intern a string, returns its ID */
    uint32_t intern(const std::string &s) {
        auto it = map_.find(s);
        if (it != map_.end()) return it->second;
        uint32_t id = static_cast<uint32_t>(strings_.size());
        strings_.push_back(s);
        map_[s] = id;
        return id;
    }

    /* Get string by ID */
    const std::string& get(uint32_t id) const {
        return strings_[id];
    }

    /* Lookup without interning. Returns nullopt if not found. */
    std::optional<uint32_t> find(const std::string &s) const {
        auto it = map_.find(s);
        if (it != map_.end()) return it->second;
        return std::nullopt;
    }

    size_t size() const { return strings_.size(); }

    void clear() {
        strings_.clear();
        map_.clear();
    }

    /* Reserve space */
    void reserve(size_t n) {
        strings_.reserve(n);
        map_.reserve(n);
    }

private:
    std::vector<std::string> strings_;
    std::unordered_map<std::string, uint32_t> map_;
};

/* ================================================================== */
/*  Columnar storage for a single table                               */
/* ================================================================== */

/*
 * Each column is stored in a separate typed array for cache-friendly
 * sequential access. String columns use interned uint32_t IDs.
 *
 * Column type mapping:
 *   INT      → int64_cols_[col_idx]
 *   DECIMAL  → double_cols_[col_idx]
 *   VARCHAR  → string_id_cols_[col_idx] + string_pools_[col_idx]
 *   TEXT     → string_id_cols_[col_idx] + string_pools_[col_idx]
 *   DATETIME → string_id_cols_[col_idx] + string_pools_[col_idx]
 */
struct ColumnStore {
    /* Maps each schema column index to its position within the typed array */
    std::vector<int> col_to_typed_idx;    // schema col → typed index
    std::vector<ColumnType> col_types;     // type of each schema column

    /* Typed column arrays */
    std::vector<std::vector<int64_t>>  int64_cols;
    std::vector<std::vector<double>>   double_cols;
    std::vector<std::vector<uint32_t>> string_id_cols;
    std::vector<StringPool>            string_pools;

    /* Expiry timestamps (0 = no expiry). Only allocated if TTL is used. */
    std::vector<int64_t> expiry_times;

    /* Deletion bitmap: true = deleted (lazy deletion) */
    std::vector<uint8_t> deleted;

    /* Total number of rows (including deleted) */
    size_t row_count = 0;
    /* Number of live (non-deleted) rows */
    size_t live_count = 0;

    void init(const std::vector<ColumnDef> &columns) {
        col_types.resize(columns.size());
        col_to_typed_idx.resize(columns.size());

        int int_idx = 0, dbl_idx = 0, str_idx = 0;
        for (size_t i = 0; i < columns.size(); ++i) {
            col_types[i] = columns[i].type;
            switch (columns[i].type) {
                case ColumnType::INT:
                    col_to_typed_idx[i] = int_idx++;
                    break;
                case ColumnType::DECIMAL:
                    col_to_typed_idx[i] = dbl_idx++;
                    break;
                case ColumnType::VARCHAR:
                case ColumnType::TEXT:
                case ColumnType::DATETIME:
                    col_to_typed_idx[i] = str_idx++;
                    break;
            }
        }
        int64_cols.resize(int_idx);
        double_cols.resize(dbl_idx);
        string_id_cols.resize(str_idx);
        string_pools.resize(str_idx);
    }

    void reserve(size_t n) {
        for (auto &v : int64_cols)     v.reserve(n);
        for (auto &v : double_cols)    v.reserve(n);
        for (auto &v : string_id_cols) v.reserve(n);
        for (auto &p : string_pools)   p.reserve(n);
        deleted.reserve(n);
        expiry_times.reserve(n);
    }

    void clear_all() {
        for (auto &v : int64_cols)     v.clear();
        for (auto &v : double_cols)    v.clear();
        for (auto &v : string_id_cols) v.clear();
        for (auto &p : string_pools)   p.clear();
        deleted.clear();
        expiry_times.clear();
        row_count = 0;
        live_count = 0;
    }

    /* Convert a column value at row_idx to string */
    std::string value_at(int col_idx, size_t row_idx) const {
        int typed = col_to_typed_idx[col_idx];
        switch (col_types[col_idx]) {
            case ColumnType::INT:
                return std::to_string(int64_cols[typed][row_idx]);
            case ColumnType::DECIMAL: {
                char buf[64];
                snprintf(buf, sizeof(buf), "%.15g", double_cols[typed][row_idx]);
                return buf;
            }
            case ColumnType::VARCHAR:
            case ColumnType::TEXT:
            case ColumnType::DATETIME:
                return string_pools[typed].get(string_id_cols[typed][row_idx]);
        }
        return "NULL";
    }

    /* Get int64 value directly */
    int64_t get_int64(int col_idx, size_t row_idx) const {
        return int64_cols[col_to_typed_idx[col_idx]][row_idx];
    }

    /* Get double value directly */
    double get_double(int col_idx, size_t row_idx) const {
        return double_cols[col_to_typed_idx[col_idx]][row_idx];
    }

    /* Get string ID directly */
    uint32_t get_string_id(int col_idx, size_t row_idx) const {
        return string_id_cols[col_to_typed_idx[col_idx]][row_idx];
    }

    /* Get raw pointer to int64 column for tight loop scanning */
    const int64_t* int64_data(int col_idx) const {
        return int64_cols[col_to_typed_idx[col_idx]].data();
    }

    /* Get raw pointer to double column for tight loop scanning */
    const double* double_data(int col_idx) const {
        return double_cols[col_to_typed_idx[col_idx]].data();
    }

    /* Get raw pointer to string_id column */
    const uint32_t* string_id_data(int col_idx) const {
        return string_id_cols[col_to_typed_idx[col_idx]].data();
    }
};

/* Converts a Value to string representation (legacy compat) */
inline std::string value_to_string(const Value &v) {
    if (std::holds_alternative<std::monostate>(v)) return "NULL";
    if (std::holds_alternative<int64_t>(v)) return std::to_string(std::get<int64_t>(v));
    if (std::holds_alternative<double>(v)) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.15g", std::get<double>(v));
        return buf;
    }
    return std::get<std::string>(v);
}

} // namespace flexql

#endif // FLEXQL_TYPES_H
