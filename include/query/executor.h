#ifndef FLEXQL_EXECUTOR_H
#define FLEXQL_EXECUTOR_H

#include "parser/ast.h"
#include "storage/storage.h"
#include "cache/cache.h"
#include "concurrency/thread_pool.h"
#include "network/protocol.h"
#include <string>
#include <vector>
#include <functional>

namespace flexql {

/*
 * Result row: column names + values as strings.
 */
struct ResultRow {
    std::vector<std::string> column_names;
    std::vector<std::string> values;
};

/*
 * Query execution result.
 */
struct QueryResult {
    bool success = false;
    std::string error;
    std::vector<ResultRow> rows;
    std::vector<std::string> network_buffers; // Pre-framed raw MSG_ROW packets
    std::vector<std::string> column_names; // for the result set
};

class QueryExecutor {
public:
    QueryExecutor(StorageEngine &storage, QueryCache &cache, ThreadPool &scan_pool);

    QueryResult execute(const Statement &stmt, const std::string &original_sql);

private:
    StorageEngine &storage_;
    QueryCache    &cache_;
    ThreadPool    &scan_pool_;

    QueryResult exec_create_table(const CreateTableStmt &stmt);
    QueryResult exec_insert(const InsertStmt &stmt);
    QueryResult exec_select(const SelectStmt &stmt, const std::string &original_sql);
    QueryResult exec_delete(const DeleteStmt &stmt);

    /* Apply WHERE filter to a row — supports all comparison operators */
    bool matches_where(const Row &row, const TableSchema &schema,
                       const WhereClause &where) const;

    /* Parse a string value to a Value based on column type */
    Value parse_value(const std::string &str, ColumnType type) const;
};

} // namespace flexql

#endif // FLEXQL_EXECUTOR_H
