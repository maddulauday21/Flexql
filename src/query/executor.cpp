#include "query/executor.h"
#include <algorithm>
#include <sstream>
#include <cmath>
#include <unordered_map>

#include <mutex>
#include <condition_variable>
#include <atomic>
#include <thread>

namespace flexql {

QueryExecutor::QueryExecutor(StorageEngine &storage, QueryCache &cache, ThreadPool &scan_pool)
    : storage_(storage), cache_(cache), scan_pool_(scan_pool) {}

QueryResult QueryExecutor::execute(const Statement &stmt, const std::string &sql) {
    switch (stmt.type) {
        case StmtType::CREATE_TABLE: return exec_create_table(*stmt.create_table);
        case StmtType::INSERT:       return exec_insert(*stmt.insert);
        case StmtType::SELECT:       return exec_select(*stmt.select, sql);
        case StmtType::DELETE_STMT:  return exec_delete(*stmt.delete_stmt);
    }
    return {false, "Unknown statement type", {}, {}};
}

/* ------------------------------------------------------------------ */
/*  CREATE TABLE                                                      */
/* ------------------------------------------------------------------ */

QueryResult QueryExecutor::exec_create_table(const CreateTableStmt &s) {
    TableSchema schema;
    schema.table_name = s.table_name;
    schema.columns    = s.columns;
    for (size_t i = 0; i < schema.columns.size(); ++i) {
        if (schema.columns[i].primary_key) {
            schema.primary_key_index = static_cast<int>(i);
            break;
        }
    }
    std::string err = storage_.create_table(schema, s.if_not_exists);
    if (!err.empty()) return {false, err, {}, {}};
    cache_.invalidate_all();
    return {true, "", {}, {}};
}

/* ------------------------------------------------------------------ */
/*  INSERT                                                            */
/* ------------------------------------------------------------------ */

Value QueryExecutor::parse_value(const std::string &str, ColumnType type) const {
    if (str == "NULL") return Value{std::monostate{}};
    switch (type) {
        case ColumnType::INT:      return Value{static_cast<int64_t>(std::stoll(str))};
        case ColumnType::DECIMAL:  return Value{std::stod(str)};
        case ColumnType::VARCHAR:
        case ColumnType::TEXT:
        case ColumnType::DATETIME: return Value{str};
    }
    return Value{str};
}

QueryResult QueryExecutor::exec_insert(const InsertStmt &s) {
    Table *tbl = storage_.get_table(s.table_name);
    if (!tbl) return {false, "Table '" + s.table_name + "' does not exist", {}, {}};

    size_t expected_cols = tbl->schema.columns.size();

    /* Build all row values */
    std::vector<std::vector<Value>> all_vals;
    all_vals.reserve(s.row_values.size());

    for (const auto &raw_row : s.row_values) {
        if (raw_row.size() != expected_cols)
            return {false, "Column count mismatch", {}, {}};

        std::vector<Value> vals;
        vals.reserve(raw_row.size());
        for (size_t i = 0; i < raw_row.size(); ++i)
            vals.push_back(parse_value(raw_row[i], tbl->schema.columns[i].type));
        all_vals.push_back(std::move(vals));
    }

    /* Use batch insert for multiple rows */
    if (all_vals.size() == 1) {
        std::string err = storage_.insert_row(s.table_name, all_vals[0], s.ttl_seconds);
        if (!err.empty()) return {false, err, {}, {}};
    } else {
        std::string err = storage_.insert_rows_batch(s.table_name, all_vals, s.ttl_seconds);
        if (!err.empty()) return {false, err, {}, {}};
    }

    cache_.invalidate_table(s.table_name);
    return {true, "", {}, {}};
}

/* ------------------------------------------------------------------ */
/*  DELETE                                                            */
/* ------------------------------------------------------------------ */

QueryResult QueryExecutor::exec_delete(const DeleteStmt &s) {
    Table *tbl = storage_.get_table(s.table_name);
    if (!tbl) return {false, "Table '" + s.table_name + "' does not exist", {}, {}};

    if (!s.where) {
        std::string err = storage_.delete_all_rows(s.table_name);
        if (!err.empty()) return {false, err, {}, {}};
    } else {
        int ci = tbl->schema.find_column(s.where->column);
        if (ci < 0) return {false, "Column '" + s.where->column + "' not found", {}, {}};
        std::string err = storage_.delete_rows(s.table_name, ci, s.where->op, s.where->value);
        if (!err.empty()) return {false, err, {}, {}};
    }

    cache_.invalidate_table(s.table_name);
    return {true, "", {}, {}};
}

/* ------------------------------------------------------------------ */
/*  WHERE helper — typed columnar comparison                          */
/* ------------------------------------------------------------------ */

bool QueryExecutor::matches_where(const Row &row, const TableSchema &schema,
                                  const WhereClause &wh) const {
    // Legacy compat — not used in hot path
    int ci = schema.find_column(wh.column);
    if (ci < 0) return false;
    std::string cell = value_to_string(row.values[ci]);
    if (wh.op == "=") return cell == wh.value;
    try {
        double lhs = std::stod(cell);
        double rhs = std::stod(wh.value);
        if (wh.op == ">")  return lhs > rhs;
        if (wh.op == "<")  return lhs < rhs;
        if (wh.op == ">=") return lhs >= rhs;
        if (wh.op == "<=") return lhs <= rhs;
    } catch (...) {
        if (wh.op == ">")  return cell > wh.value;
        if (wh.op == "<")  return cell < wh.value;
        if (wh.op == ">=") return cell >= wh.value;
        if (wh.op == "<=") return cell <= wh.value;
    }
    return false;
}

/* Columnar WHERE filter: returns matching row indices */
static void filter_rows_columnar(const ColumnStore &cs, const TableSchema &schema,
                                  const WhereClause &wh,
                                  std::vector<size_t> &result_indices,
                                  ThreadPool &scan_pool) {
    int ci = schema.find_column(wh.column);
    if (ci < 0) return;

    ColumnType ctype = cs.col_types[ci];
    int typed = cs.col_to_typed_idx[ci];
    size_t n = cs.row_count;

    auto parallel_filter = [&](auto&& check_match) {
        if (n < 100000) {
            for (size_t i = 0; i < n; ++i)
                if (!cs.deleted[i] && check_match(i)) result_indices.push_back(i);
        } else {
            size_t num_threads = std::thread::hardware_concurrency();
            if (num_threads == 0) num_threads = 4;
            std::vector<std::vector<size_t>> local_results(num_threads);
            std::atomic<int> pending_tasks(num_threads);
            std::mutex m;
            std::condition_variable cv;

            size_t chunk_size = (n + num_threads - 1) / num_threads;
            for (size_t t = 0; t < num_threads; ++t) {
                size_t start = t * chunk_size;
                size_t end = std::min(start + chunk_size, n);
                scan_pool.submit([start, end, t, &cs, &local_results, &check_match, &pending_tasks, &m, &cv]() {
                    auto &local = local_results[t];
                    local.reserve((end - start) / 2);
                    for (size_t i = start; i < end; ++i) {
                        if (!cs.deleted[i] && check_match(i)) local.push_back(i);
                    }
                    if (--pending_tasks == 0) {
                        std::lock_guard<std::mutex> lk(m);
                        cv.notify_one();
                    }
                });
            }

            std::unique_lock<std::mutex> lk(m);
            cv.wait(lk, [&]{ return pending_tasks == 0; });

            size_t total = 0;
            for (auto &lr : local_results) total += lr.size();
            result_indices.reserve(result_indices.size() + total);
            for (auto &lr : local_results) {
                result_indices.insert(result_indices.end(), lr.begin(), lr.end());
            }
        }
    };

    if (ctype == ColumnType::INT) {
        const int64_t *data = cs.int64_cols[typed].data();
        int64_t rhs = 0;
        try { rhs = std::stoll(wh.value); } catch (...) { return; }

        if (wh.op == "=") parallel_filter([&](size_t i) { return data[i] == rhs; });
        else if (wh.op == ">") parallel_filter([&](size_t i) { return data[i] > rhs; });
        else if (wh.op == "<") parallel_filter([&](size_t i) { return data[i] < rhs; });
        else if (wh.op == ">=") parallel_filter([&](size_t i) { return data[i] >= rhs; });
        else if (wh.op == "<=") parallel_filter([&](size_t i) { return data[i] <= rhs; });

    } else if (ctype == ColumnType::DECIMAL) {
        const double *data = cs.double_cols[typed].data();
        double rhs = 0;
        try { rhs = std::stod(wh.value); } catch (...) { return; }

        if (wh.op == "=") parallel_filter([&](size_t i) { return data[i] == rhs; });
        else if (wh.op == ">") parallel_filter([&](size_t i) { return data[i] > rhs; });
        else if (wh.op == "<") parallel_filter([&](size_t i) { return data[i] < rhs; });
        else if (wh.op == ">=") parallel_filter([&](size_t i) { return data[i] >= rhs; });
        else if (wh.op == "<=") parallel_filter([&](size_t i) { return data[i] <= rhs; });

    } else {
        const uint32_t *data = cs.string_id_cols[typed].data();
        const StringPool &pool = cs.string_pools[typed];

        if (wh.op == "=") {
            auto rhs_id = pool.find(wh.value);
            if (rhs_id.has_value()) {
                uint32_t target = rhs_id.value();
                parallel_filter([&](size_t i) { return data[i] == target; });
            }
        } else {
            parallel_filter([&](size_t i) {
                const std::string &cell = pool.get(data[i]);
                try {
                    double lhs = std::stod(cell);
                    double rhs = std::stod(wh.value);
                    if (wh.op == ">") return lhs > rhs;
                    if (wh.op == "<") return lhs < rhs;
                    if (wh.op == ">=") return lhs >= rhs;
                    if (wh.op == "<=") return lhs <= rhs;
                } catch (...) {
                    if (wh.op == ">") return cell > wh.value;
                    if (wh.op == "<") return cell < wh.value;
                    if (wh.op == ">=") return cell >= wh.value;
                    if (wh.op == "<=") return cell <= wh.value;
                }
                return false;
            });
        }
    }
}

/* ------------------------------------------------------------------ */
/*  SELECT                                                            */
/* ------------------------------------------------------------------ */

QueryResult QueryExecutor::exec_select(const SelectStmt &s, const std::string &sql) {
    /* --- cache hit? --- */
    auto cached = cache_.get(sql);
    if (cached.has_value()) {
        QueryResult res; res.success = true;
        std::istringstream iss(cached.value());
        std::string line;
        if (std::getline(iss, line)) {
            std::istringstream cs(line); std::string c;
            while (std::getline(cs, c, '\t')) res.column_names.push_back(c);
        }
        while (std::getline(iss, line)) {
            if (line.empty()) continue;
            ResultRow rr; rr.column_names = res.column_names;
            std::istringstream vs(line); std::string v;
            while (std::getline(vs, v, '\t')) rr.values.push_back(v);
            res.rows.push_back(std::move(rr));
        }
        return res;
    }

    Table *tbl = storage_.get_table(s.table_name);
    if (!tbl) return {false, "Table '" + s.table_name + "' does not exist", {}, {}};

    QueryResult res; res.success = true;

    /* ============================================================== */
    /*  INNER JOIN path — hash join                                   */
    /* ============================================================== */
    if (s.join) {
        Table *rtbl = storage_.get_table(s.join->join_table);
        if (!rtbl) return {false, "Table '" + s.join->join_table + "' does not exist", {}, {}};

        Table *lt = tbl, *rt = rtbl;
        if (s.join->left_table == rtbl->schema.table_name) std::swap(lt, rt);

        int lcol = lt->schema.find_column(s.join->left_column);
        int rcol = rt->schema.find_column(s.join->right_column);
        if (lcol < 0 || rcol < 0)
            return {false, "Join column not found", {}, {}};

        /* Column names */
        if (s.select_all) {
            for (auto &c : lt->schema.columns)
                res.column_names.push_back(lt->schema.table_name + "." + c.name);
            for (auto &c : rt->schema.columns)
                res.column_names.push_back(rt->schema.table_name + "." + c.name);
        } else {
            res.column_names = s.columns;
        }

        /* Acquire locks in consistent order */
        Table *first  = (lt < rt) ? lt : rt;
        Table *second = (lt < rt) ? rt : lt;
        std::shared_lock<std::shared_mutex> lk1(first->mutex);
        std::shared_lock<std::shared_mutex> lk2(second->mutex);

        /* === Hash Join: use typed keys when possible === */
        bool join_int = (rt->columns.col_types[rcol] == ColumnType::INT &&
                         lt->columns.col_types[lcol] == ColumnType::INT);

        std::unordered_multimap<int64_t, size_t> int_hash_table;
        std::unordered_multimap<std::string, size_t> str_hash_table;

        if (join_int) {
            int_hash_table.reserve(rt->columns.row_count);
            for (size_t i = 0; i < rt->columns.row_count; ++i) {
                if (rt->columns.deleted[i]) continue;
                int64_t key = rt->columns.get_int64(rcol, i);
                int_hash_table.emplace(key, i);
            }
        } else {
            str_hash_table.reserve(rt->columns.row_count);
            for (size_t i = 0; i < rt->columns.row_count; ++i) {
                if (rt->columns.deleted[i]) continue;
                std::string key = rt->columns.value_at(rcol, i);
                str_hash_table.emplace(key, i);
            }
        }

        /* Probe with left table */
        auto probe_matches = [&](size_t li, auto &ht, auto lkey) {
            auto range = ht.equal_range(lkey);
            for (auto it = range.first; it != range.second; ++it) {
                size_t ri = it->second;

                /* WHERE filter */
                if (s.where) {
                    bool ok = false;
                    Table *filter_tbl = nullptr;
                    size_t filter_row = 0;

                    if (!s.where->table_qualifier.empty()) {
                        if (s.where->table_qualifier == lt->schema.table_name) {
                            filter_tbl = lt; filter_row = li;
                        } else {
                            filter_tbl = rt; filter_row = ri;
                        }
                    } else {
                        int ci = lt->schema.find_column(s.where->column);
                        if (ci >= 0) { filter_tbl = lt; filter_row = li; }
                        else { filter_tbl = rt; filter_row = ri; }
                    }

                    if (filter_tbl) {
                        int wci = filter_tbl->schema.find_column(s.where->column);
                        if (wci >= 0) {
                            std::string cell = filter_tbl->columns.value_at(wci, filter_row);
                            if (s.where->op == "=") {
                                ok = (cell == s.where->value);
                            } else {
                                try {
                                    double lhs = std::stod(cell);
                                    double rhs = std::stod(s.where->value);
                                    if (s.where->op == ">")       ok = lhs > rhs;
                                    else if (s.where->op == "<")  ok = lhs < rhs;
                                    else if (s.where->op == ">=") ok = lhs >= rhs;
                                    else if (s.where->op == "<=") ok = lhs <= rhs;
                                } catch (...) {
                                    if (s.where->op == ">")       ok = cell > s.where->value;
                                    else if (s.where->op == "<")  ok = cell < s.where->value;
                                    else if (s.where->op == ">=") ok = cell >= s.where->value;
                                    else if (s.where->op == "<=") ok = cell <= s.where->value;
                                }
                            }
                        }
                    }
                    if (!ok) continue;
                }

                /* Build result row */
                ResultRow row;
                if (s.select_all) {
                    row.values.reserve(lt->schema.columns.size() + rt->schema.columns.size());
                    for (int c = 0; c < (int)lt->schema.columns.size(); ++c)
                        row.values.push_back(lt->columns.value_at(c, li));
                    for (int c = 0; c < (int)rt->schema.columns.size(); ++c)
                        row.values.push_back(rt->columns.value_at(c, ri));
                } else {
                    row.values.reserve(s.columns.size());
                    for (size_t c = 0; c < s.columns.size(); ++c) {
                        const std::string &q = s.col_qualifiers[c];
                        const std::string &cn = s.columns[c];
                        Table *src; size_t src_row;
                        if (!q.empty()) {
                            if (q == lt->schema.table_name) { src = lt; src_row = li; }
                            else { src = rt; src_row = ri; }
                        } else {
                            int ci = lt->schema.find_column(cn);
                            if (ci >= 0) { src = lt; src_row = li; }
                            else { src = rt; src_row = ri; }
                        }
                        int ci = src->schema.find_column(cn);
                        row.values.push_back(ci >= 0 ? src->columns.value_at(ci, src_row) : "NULL");
                    }
                }
                res.rows.push_back(std::move(row));
            }
        };

        for (size_t li = 0; li < lt->columns.row_count; ++li) {
            if (lt->columns.deleted[li]) continue;
            if (join_int) {
                int64_t lkey = lt->columns.get_int64(lcol, li);
                probe_matches(li, int_hash_table, lkey);
            } else {
                std::string lkey = lt->columns.value_at(lcol, li);
                probe_matches(li, str_hash_table, lkey);
            }
        }
    }
    /* ============================================================== */
    /*  Simple SELECT (no join) — columnar with late materialization   */
    /* ============================================================== */
    else {
        std::shared_lock<std::shared_mutex> lock(tbl->mutex);
        const auto &cs = tbl->columns;

        /* Validate columns */
        std::vector<int> col_idx;
        if (s.select_all) {
            for (size_t i = 0; i < tbl->schema.columns.size(); ++i) {
                col_idx.push_back(static_cast<int>(i));
                res.column_names.push_back(tbl->schema.columns[i].name);
            }
        } else {
            for (const auto &cn : s.columns) {
                int ci = tbl->schema.find_column(cn);
                if (ci < 0) return {false, "Column '" + cn + "' not found", {}, {}};
                col_idx.push_back(ci);
                res.column_names.push_back(cn);
            }
        }

        /* === Late materialization: first filter, then project === */
        std::vector<size_t> matching_rows;

        if (s.where) {
            /* Try hash index for PK equality */
            bool used_index = false;
            if (s.where->op == "=" && tbl->schema.primary_key_index >= 0) {
                int pk_col = tbl->schema.primary_key_index;
                if (tbl->schema.columns[pk_col].name == s.where->column) {
                    try {
                        int64_t key = std::stoll(s.where->value);
                        auto it = tbl->hash_index.find(key);
                        if (it != tbl->hash_index.end() && !cs.deleted[it->second]) {
                            matching_rows.push_back(it->second);
                        }
                        used_index = true;
                    } catch (...) { /* Fall through to scan */ }
                }
                /* Also try for DECIMAL PK */
                if (!used_index && cs.col_types[pk_col] == ColumnType::DECIMAL) {
                    try {
                        int64_t key = static_cast<int64_t>(std::stod(s.where->value));
                        auto it = tbl->hash_index.find(key);
                        if (it != tbl->hash_index.end() && !cs.deleted[it->second]) {
                            matching_rows.push_back(it->second);
                        }
                        used_index = true;
                    } catch (...) {}
                }
            }

            if (!used_index) {
                /* Columnar scan with typed comparison */
                matching_rows.reserve(std::min(cs.live_count, (size_t)10000));
                filter_rows_columnar(cs, tbl->schema, *s.where, matching_rows, scan_pool_);
            }
        } else {
            /* No WHERE: all non-deleted rows */
            matching_rows.reserve(cs.live_count);
            for (size_t i = 0; i < cs.row_count; ++i) {
                if (!cs.deleted[i]) matching_rows.push_back(i);
            }
        }

        /* === Zero-Copy Parallel Network Framing === */
        size_t n_match = matching_rows.size();
        if (s.order_by_column.empty() && n_match >= 10000) {
            size_t num_threads = std::thread::hardware_concurrency();
            if (num_threads == 0) num_threads = 4;
            std::atomic<int> pending_tasks(num_threads);
            std::mutex m;
            std::condition_variable cv;
            res.network_buffers.resize(num_threads);

            size_t chunk_size = (n_match + num_threads - 1) / num_threads;
            for (size_t t = 0; t < num_threads; ++t) {
                size_t start = t * chunk_size;
                size_t end = std::min(start + chunk_size, n_match);
                scan_pool_.submit([start, end, t, &matching_rows, &res, &col_idx, &cs, &pending_tasks, &m, &cv]() {
                    std::string send_buf;
                    send_buf.reserve((end - start) * 64);
                    std::string row_buf;
                    row_buf.reserve(256);
                    for (size_t k = start; k < end; ++k) {
                        row_buf.clear();
                        for (size_t i = 0; i < col_idx.size(); ++i) {
                            if (i) row_buf += '\t';
                            row_buf += cs.value_at(col_idx[i], matching_rows[k]);
                        }
                        frame_message(send_buf, MsgType::MSG_ROW, row_buf);
                    }
                    res.network_buffers[t] = std::move(send_buf);

                    if (--pending_tasks == 0) {
                        std::lock_guard<std::mutex> lk(m);
                        cv.notify_one();
                    }
                });
            }
            std::unique_lock<std::mutex> lk(m);
            cv.wait(lk, [&]{ return pending_tasks == 0; });
            return res; // Immediate short-circuit bypassing slow local cache loops!
        }

        /* === Safe Materialize for Small/Ordered datasets === */
        res.rows.resize(n_match);
        for (size_t k = 0; k < n_match; ++k) {
            ResultRow &rr = res.rows[k];
            rr.values.reserve(col_idx.size());
            for (int ci : col_idx) {
                rr.values.push_back(cs.value_at(ci, matching_rows[k]));
            }
        }
    }

    /* --- ORDER BY --- */
    if (!s.order_by_column.empty() && !res.rows.empty()) {
        int order_col = -1;
        for (size_t i = 0; i < res.column_names.size(); ++i) {
            if (res.column_names[i] == s.order_by_column) {
                order_col = static_cast<int>(i);
                break;
            }
        }
        if (order_col >= 0) {
            bool asc = s.order_by_asc;
            std::sort(res.rows.begin(), res.rows.end(),
                [order_col, asc](const ResultRow &a, const ResultRow &b) {
                    const std::string &va = a.values[order_col];
                    const std::string &vb = b.values[order_col];
                    try {
                        double da = std::stod(va);
                        double db = std::stod(vb);
                        return asc ? da < db : da > db;
                    } catch (...) {}
                    return asc ? va < vb : va > vb;
                });
        }
    }

    /* --- cache the result --- */
    {
        std::ostringstream oss;
        for (size_t i = 0; i < res.column_names.size(); ++i) {
            if (i) oss << '\t';
            oss << res.column_names[i];
        }
        oss << '\n';
        for (const auto &rr : res.rows) {
            for (size_t i = 0; i < rr.values.size(); ++i) {
                if (i) oss << '\t';
                oss << rr.values[i];
            }
            oss << '\n';
        }
        cache_.put(sql, oss.str());
    }
    return res;
}

} // namespace flexql
