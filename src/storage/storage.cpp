#include "storage/storage.h"
#include <algorithm>
#include <cmath>

namespace flexql {

/* ------------------------------------------------------------------ */
/*  Helper: append a row of values to columnar arrays                 */
/* ------------------------------------------------------------------ */

void StorageEngine::append_row_to_columns(Table *tbl, const std::vector<Value> &values, int64_t expiry) {
    auto &cs = tbl->columns;
    size_t row_idx = cs.row_count;

    for (size_t i = 0; i < values.size(); ++i) {
        int typed = cs.col_to_typed_idx[i];
        switch (cs.col_types[i]) {
            case ColumnType::INT: {
                int64_t v = 0;
                if (std::holds_alternative<int64_t>(values[i]))
                    v = std::get<int64_t>(values[i]);
                else if (std::holds_alternative<double>(values[i]))
                    v = static_cast<int64_t>(std::get<double>(values[i]));
                cs.int64_cols[typed].push_back(v);
                break;
            }
            case ColumnType::DECIMAL: {
                double v = 0.0;
                if (std::holds_alternative<double>(values[i]))
                    v = std::get<double>(values[i]);
                else if (std::holds_alternative<int64_t>(values[i]))
                    v = static_cast<double>(std::get<int64_t>(values[i]));
                cs.double_cols[typed].push_back(v);
                break;
            }
            case ColumnType::VARCHAR:
            case ColumnType::TEXT:
            case ColumnType::DATETIME: {
                std::string s;
                if (std::holds_alternative<std::string>(values[i]))
                    s = std::get<std::string>(values[i]);
                else
                    s = value_to_string(values[i]);
                uint32_t id = cs.string_pools[typed].intern(s);
                cs.string_id_cols[typed].push_back(id);
                break;
            }
        }
    }

    cs.deleted.push_back(false);
    cs.expiry_times.push_back(expiry);
    cs.row_count++;
    cs.live_count++;

    /* Update hash index for primary key */
    if (tbl->schema.primary_key_index >= 0) {
        int pk_col = tbl->schema.primary_key_index;
        int typed = cs.col_to_typed_idx[pk_col];
        if (cs.col_types[pk_col] == ColumnType::INT) {
            int64_t key = cs.int64_cols[typed][row_idx];
            tbl->hash_index[key] = row_idx;
            tbl->index.insert(key, row_idx);
        } else if (cs.col_types[pk_col] == ColumnType::DECIMAL) {
            int64_t key = static_cast<int64_t>(cs.double_cols[typed][row_idx]);
            tbl->hash_index[key] = row_idx;
        }
    }
}

/* ------------------------------------------------------------------ */
/*  CREATE TABLE                                                      */
/* ------------------------------------------------------------------ */

std::string StorageEngine::create_table(const TableSchema &schema, bool if_not_exists) {
    std::unique_lock<std::shared_mutex> lock(tables_mutex_);

    if (tables_.count(schema.table_name)) {
        if (if_not_exists) return ""; // silently succeed
        return "Table '" + schema.table_name + "' already exists";
    }

    /* Primary key must be INT (B+ tree maps int64_t) */
    if (schema.primary_key_index >= 0) {
        const auto &pk = schema.columns[schema.primary_key_index];
        if (pk.type != ColumnType::INT)
            return "Primary key column '" + pk.name + "' must be of type INT";
    }

    auto tbl = std::make_unique<Table>();
    tbl->schema = schema;
    tbl->columns.init(schema.columns);
    tables_[schema.table_name] = std::move(tbl);
    return "";
}

/* ------------------------------------------------------------------ */
/*  INSERT single row                                                 */
/* ------------------------------------------------------------------ */

std::string StorageEngine::insert_row(const std::string &table_name,
                                      const std::vector<Value> &values,
                                      int64_t ttl_seconds) {
    std::shared_lock<std::shared_mutex> map_lock(tables_mutex_);
    auto it = tables_.find(table_name);
    if (it == tables_.end())
        return "Table '" + table_name + "' does not exist";

    Table *tbl = it->second.get();
    std::unique_lock<std::shared_mutex> tlock(tbl->mutex);

    if (values.size() != tbl->schema.columns.size())
        return "Column count mismatch: expected " +
               std::to_string(tbl->schema.columns.size()) +
               " but got " + std::to_string(values.size());

    /* Check PK uniqueness */
    if (tbl->schema.primary_key_index >= 0) {
        const auto &v = values[tbl->schema.primary_key_index];
        int64_t key = 0;
        if (std::holds_alternative<int64_t>(v)) key = std::get<int64_t>(v);
        else if (std::holds_alternative<double>(v)) key = static_cast<int64_t>(std::get<double>(v));
        if (tbl->hash_index.count(key))
            return "Duplicate primary key: " + std::to_string(key);
    }

    int64_t expiry = 0;
    if (ttl_seconds > 0) {
        auto now = std::chrono::system_clock::now();
        expiry = std::chrono::duration_cast<std::chrono::seconds>(
            now.time_since_epoch()).count() + ttl_seconds;
    }

    append_row_to_columns(tbl, values, expiry);
    return "";
}

/* ------------------------------------------------------------------ */
/*  BATCH INSERT                                                      */
/* ------------------------------------------------------------------ */

std::string StorageEngine::insert_rows_batch(const std::string &table_name,
                                              const std::vector<std::vector<Value>> &all_values,
                                              int64_t ttl_seconds) {
    std::shared_lock<std::shared_mutex> map_lock(tables_mutex_);
    auto it = tables_.find(table_name);
    if (it == tables_.end())
        return "Table '" + table_name + "' does not exist";

    Table *tbl = it->second.get();
    std::unique_lock<std::shared_mutex> tlock(tbl->mutex);

    size_t expected_cols = tbl->schema.columns.size();

    /* Pre-allocate space */
    tbl->columns.reserve(tbl->columns.row_count + all_values.size());
    tbl->hash_index.reserve(tbl->hash_index.size() + all_values.size());

    int64_t expiry = 0;
    if (ttl_seconds > 0) {
        auto now = std::chrono::system_clock::now();
        expiry = std::chrono::duration_cast<std::chrono::seconds>(
            now.time_since_epoch()).count() + ttl_seconds;
    }

    for (const auto &values : all_values) {
        if (values.size() != expected_cols)
            return "Column count mismatch: expected " +
                   std::to_string(expected_cols) +
                   " but got " + std::to_string(values.size());

        /* Check PK uniqueness */
        if (tbl->schema.primary_key_index >= 0) {
            const auto &v = values[tbl->schema.primary_key_index];
            int64_t key = 0;
            if (std::holds_alternative<int64_t>(v)) key = std::get<int64_t>(v);
            else if (std::holds_alternative<double>(v)) key = static_cast<int64_t>(std::get<double>(v));
            if (tbl->hash_index.count(key))
                return "Duplicate primary key: " + std::to_string(key);
        }

        append_row_to_columns(tbl, values, expiry);
    }

    return "";
}

/* ------------------------------------------------------------------ */
/*  DELETE                                                            */
/* ------------------------------------------------------------------ */

std::string StorageEngine::delete_all_rows(const std::string &table_name) {
    std::shared_lock<std::shared_mutex> map_lock(tables_mutex_);
    auto it = tables_.find(table_name);
    if (it == tables_.end())
        return "Table '" + table_name + "' does not exist";

    Table *tbl = it->second.get();
    std::unique_lock<std::shared_mutex> tlock(tbl->mutex);

    tbl->columns.clear_all();
    tbl->hash_index.clear();
    tbl->index.clear();
    return "";
}

std::string StorageEngine::delete_rows(const std::string &table_name,
                                       int col_idx, const std::string &op,
                                       const std::string &value) {
    std::shared_lock<std::shared_mutex> map_lock(tables_mutex_);
    auto it = tables_.find(table_name);
    if (it == tables_.end())
        return "Table '" + table_name + "' does not exist";

    Table *tbl = it->second.get();
    std::unique_lock<std::shared_mutex> tlock(tbl->mutex);

    auto &cs = tbl->columns;
    ColumnType ctype = cs.col_types[col_idx];

    for (size_t i = 0; i < cs.row_count; ++i) {
        if (cs.deleted[i]) continue;

        bool match = false;
        std::string cell = cs.value_at(col_idx, i);

        if (op == "=") {
            match = (cell == value);
        } else {
            try {
                double lhs = std::stod(cell);
                double rhs = std::stod(value);
                if (op == ">")       match = lhs > rhs;
                else if (op == "<")  match = lhs < rhs;
                else if (op == ">=") match = lhs >= rhs;
                else if (op == "<=") match = lhs <= rhs;
            } catch (...) {
                if (op == ">")       match = cell > value;
                else if (op == "<")  match = cell < value;
                else if (op == ">=") match = cell >= value;
                else if (op == "<=") match = cell <= value;
            }
        }

        if (match) {
            cs.deleted[i] = true;
            cs.live_count--;

            /* Remove from hash index and B+ tree */
            if (tbl->schema.primary_key_index >= 0) {
                int pk_col = tbl->schema.primary_key_index;
                int pk_typed = cs.col_to_typed_idx[pk_col];
                if (cs.col_types[pk_col] == ColumnType::INT) {
                    int64_t pk_val = cs.int64_cols[pk_typed][i];
                    tbl->hash_index.erase(pk_val);
                    tbl->index.remove(pk_val);
                } else if (cs.col_types[pk_col] == ColumnType::DECIMAL) {
                    int64_t pk_val = static_cast<int64_t>(cs.double_cols[pk_typed][i]);
                    tbl->hash_index.erase(pk_val);
                }
            }
        }
    }

    return "";
}

/* ------------------------------------------------------------------ */
/*  GETTERS                                                           */
/* ------------------------------------------------------------------ */

Table* StorageEngine::get_table(const std::string &table_name) {
    std::shared_lock<std::shared_mutex> lock(tables_mutex_);
    auto it = tables_.find(table_name);
    return it != tables_.end() ? it->second.get() : nullptr;
}

std::vector<std::string> StorageEngine::get_table_names() const {
    std::shared_lock<std::shared_mutex> lock(tables_mutex_);
    std::vector<std::string> names;
    names.reserve(tables_.size());
    for (const auto &p : tables_) names.push_back(p.first);
    return names;
}

} // namespace flexql
