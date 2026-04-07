#ifndef FLEXQL_AST_H
#define FLEXQL_AST_H

#include <string>
#include <vector>
#include <memory>
#include "common/types.h"

namespace flexql {

enum class StmtType {
    CREATE_TABLE,
    INSERT,
    SELECT,
    DELETE_STMT
};

/* WHERE clause: single condition only */
struct WhereClause {
    std::string table_qualifier; // optional "tableA." prefix
    std::string column;
    std::string op;    // "=", ">", "<", ">=", "<="
    std::string value; // literal value as string
};

/* JOIN clause */
struct JoinClause {
    std::string join_table;
    std::string left_table;
    std::string left_column;
    std::string right_table;
    std::string right_column;
};

/* CREATE TABLE statement */
struct CreateTableStmt {
    std::string            table_name;
    std::vector<ColumnDef> columns;
    bool                   if_not_exists = false;
};

/* INSERT statement — supports multi-row */
struct InsertStmt {
    std::string                           table_name;
    std::vector<std::vector<std::string>> row_values; // each inner vector is one row
    int64_t                               ttl_seconds = 0;
};

/* SELECT statement */
struct SelectStmt {
    std::vector<std::string> columns;      // empty = "*"
    std::vector<std::string> col_qualifiers; // optional table qualifiers
    std::string              table_name;
    bool                     select_all = false;
    std::unique_ptr<WhereClause> where;
    std::unique_ptr<JoinClause>  join;
    std::string              order_by_column;
    std::string              order_by_qualifier; // optional table qualifier
    bool                     order_by_asc = true;
};

/* DELETE statement */
struct DeleteStmt {
    std::string                  table_name;
    std::unique_ptr<WhereClause> where; // optional
};

/* Top-level parsed statement */
struct Statement {
    StmtType type;
    std::unique_ptr<CreateTableStmt> create_table;
    std::unique_ptr<InsertStmt>      insert;
    std::unique_ptr<SelectStmt>      select;
    std::unique_ptr<DeleteStmt>      delete_stmt;
};

} // namespace flexql

#endif // FLEXQL_AST_H
