#include "parser/parser.h"
#include <algorithm>

namespace flexql {

Parser::Parser(const std::vector<Token> &tokens) : tokens_(tokens) {}

const Token &Parser::current() const { return tokens_[pos_]; }

const Token &Parser::peek_next() const {
    return (pos_ + 1 < tokens_.size()) ? tokens_[pos_ + 1] : tokens_.back();
}

bool Parser::at_end() const {
    return pos_ >= tokens_.size() || tokens_[pos_].type == TokenType::END_OF_INPUT;
}

const Token &Parser::advance() { return tokens_[pos_++]; }

bool Parser::match(TokenType type) {
    if (!at_end() && current().type == type) { advance(); return true; }
    return false;
}

bool Parser::match_keyword(const std::string &kw) {
    if (!at_end() && current().type == TokenType::KEYWORD && current().value == kw) {
        advance(); return true;
    }
    return false;
}

void Parser::expect(TokenType type, const std::string &msg) {
    if (!match(type))
        throw ParseError(msg + " at line " + std::to_string(current().line) +
                         ", col " + std::to_string(current().col));
}

void Parser::expect_keyword(const std::string &kw, const std::string &msg) {
    if (!match_keyword(kw))
        throw ParseError(msg + " at line " + std::to_string(current().line) +
                         ", col " + std::to_string(current().col));
}

/* ------------------------------------------------------------------ */
/*  Top-level dispatch                                                */
/* ------------------------------------------------------------------ */

std::unique_ptr<Statement> Parser::parse() {
    if (at_end()) throw ParseError("Empty statement");
    if (current().type == TokenType::KEYWORD) {
        if (current().value == "CREATE") return parse_create();
        if (current().value == "INSERT") return parse_insert();
        if (current().value == "SELECT") return parse_select();
        if (current().value == "DELETE") return parse_delete();
    }
    throw ParseError("Unknown statement: " + current().value);
}

/* ------------------------------------------------------------------ */
/*  CREATE TABLE                                                      */
/* ------------------------------------------------------------------ */

ColumnType Parser::parse_column_type() {
    if (!at_end() && current().type == TokenType::KEYWORD) {
        std::string t = current().value;
        advance();
        if (t == "INT")      return ColumnType::INT;
        if (t == "DECIMAL")  return ColumnType::DECIMAL;
        if (t == "VARCHAR")  return ColumnType::VARCHAR;
        if (t == "DATETIME") return ColumnType::DATETIME;
        if (t == "TEXT")     return ColumnType::TEXT;
        throw ParseError("Unknown column type: " + t);
    }
    throw ParseError("Expected column type");
}

ColumnDef Parser::parse_column_def() {
    ColumnDef col;
    if (current().type != TokenType::IDENTIFIER && current().type != TokenType::KEYWORD)
        throw ParseError("Expected column name");
    col.name = advance().value;
    col.type = parse_column_type();

    /* Optional size e.g. VARCHAR(64) — skip the size */
    if (!at_end() && current().type == TokenType::LPAREN) {
        advance(); // skip (
        while (!at_end() && current().type != TokenType::RPAREN)
            advance(); // skip size
        if (!at_end()) advance(); // skip )
    }

    while (!at_end() && current().type == TokenType::KEYWORD) {
        if (current().value == "PRIMARY") {
            advance();
            expect_keyword("KEY", "Expected KEY after PRIMARY");
            col.primary_key = true;
        } else if (current().value == "NOT") {
            advance();
            expect_keyword("NULL", "Expected NULL after NOT");
            col.not_null = true;
        } else {
            break;
        }
    }
    return col;
}

std::unique_ptr<Statement> Parser::parse_create() {
    expect_keyword("CREATE", "Expected CREATE");
    expect_keyword("TABLE", "Expected TABLE after CREATE");

    auto stmt = std::make_unique<Statement>();
    stmt->type = StmtType::CREATE_TABLE;
    stmt->create_table = std::make_unique<CreateTableStmt>();

    /* Optional IF NOT EXISTS */
    if (!at_end() && current().type == TokenType::KEYWORD && current().value == "IF") {
        advance();
        expect_keyword("NOT", "Expected NOT after IF");
        expect_keyword("EXISTS", "Expected EXISTS after IF NOT");
        stmt->create_table->if_not_exists = true;
    }

    if (current().type != TokenType::IDENTIFIER && current().type != TokenType::KEYWORD)
        throw ParseError("Expected table name");
    stmt->create_table->table_name = advance().value;

    expect(TokenType::LPAREN, "Expected '(' after table name");
    stmt->create_table->columns.push_back(parse_column_def());
    while (match(TokenType::COMMA))
        stmt->create_table->columns.push_back(parse_column_def());
    expect(TokenType::RPAREN, "Expected ')' after column definitions");

    match(TokenType::SEMICOLON);
    return stmt;
}

/* ------------------------------------------------------------------ */
/*  INSERT                                                            */
/* ------------------------------------------------------------------ */

std::unique_ptr<Statement> Parser::parse_insert() {
    expect_keyword("INSERT", "Expected INSERT");
    expect_keyword("INTO", "Expected INTO after INSERT");

    auto stmt = std::make_unique<Statement>();
    stmt->type = StmtType::INSERT;
    stmt->insert = std::make_unique<InsertStmt>();

    if (current().type != TokenType::IDENTIFIER && current().type != TokenType::KEYWORD)
        throw ParseError("Expected table name");
    stmt->insert->table_name = advance().value;

    expect_keyword("VALUES", "Expected VALUES");

    /* Parse multiple value groups: (v1,v2,...), (v1,v2,...), ... */
    do {
        expect(TokenType::LPAREN, "Expected '(' before values");

        std::vector<std::string> row_vals;
        while (!at_end() && current().type != TokenType::RPAREN) {
            if (current().type == TokenType::STRING_LIT  ||
                current().type == TokenType::INTEGER_LIT ||
                current().type == TokenType::DECIMAL_LIT) {
                row_vals.push_back(advance().value);
            } else if (current().type == TokenType::KEYWORD && current().value == "NULL") {
                row_vals.push_back("NULL");
                advance();
            } else {
                throw ParseError("Unexpected value in INSERT: " + current().value);
            }
            if (!at_end() && current().type == TokenType::COMMA &&
                peek_next().type != TokenType::LPAREN) {
                advance(); // skip comma between values in same row
            } else {
                break; // next token is ) or , before (
            }
        }
        expect(TokenType::RPAREN, "Expected ')' after values");
        stmt->insert->row_values.push_back(std::move(row_vals));

    } while (!at_end() && current().type == TokenType::COMMA && advance().type == TokenType::COMMA);
    // The advance() in the condition consumes the comma between row groups

    /* Optional TTL <seconds> */
    if (!at_end() && current().type == TokenType::KEYWORD && current().value == "TTL") {
        advance();
        if (current().type != TokenType::INTEGER_LIT)
            throw ParseError("Expected integer after TTL");
        stmt->insert->ttl_seconds = std::stoll(advance().value);
    }

    match(TokenType::SEMICOLON);
    return stmt;
}

/* ------------------------------------------------------------------ */
/*  DELETE                                                            */
/* ------------------------------------------------------------------ */

std::unique_ptr<Statement> Parser::parse_delete() {
    expect_keyword("DELETE", "Expected DELETE");
    expect_keyword("FROM", "Expected FROM after DELETE");

    auto stmt = std::make_unique<Statement>();
    stmt->type = StmtType::DELETE_STMT;
    stmt->delete_stmt = std::make_unique<DeleteStmt>();

    if (current().type != TokenType::IDENTIFIER && current().type != TokenType::KEYWORD)
        throw ParseError("Expected table name after DELETE FROM");
    stmt->delete_stmt->table_name = advance().value;

    /* Optional WHERE */
    if (!at_end() && current().type == TokenType::KEYWORD && current().value == "WHERE")
        stmt->delete_stmt->where = parse_where();

    match(TokenType::SEMICOLON);
    return stmt;
}

/* ------------------------------------------------------------------ */
/*  WHERE                                                             */
/* ------------------------------------------------------------------ */

std::unique_ptr<WhereClause> Parser::parse_where() {
    expect_keyword("WHERE", "Expected WHERE");
    auto wh = std::make_unique<WhereClause>();

    if (current().type != TokenType::IDENTIFIER && current().type != TokenType::KEYWORD)
        throw ParseError("Expected column name in WHERE clause");
    std::string first = advance().value;

    if (!at_end() && current().type == TokenType::DOT) {
        advance();
        wh->table_qualifier = first;
        wh->column = advance().value;
    } else {
        wh->column = first;
    }

    /* Match comparison operator: =, >, <, >=, <= */
    if (match(TokenType::EQUALS)) {
        wh->op = "=";
    } else if (match(TokenType::GREATER_EQUAL)) {
        wh->op = ">=";
    } else if (match(TokenType::LESS_EQUAL)) {
        wh->op = "<=";
    } else if (match(TokenType::GREATER_THAN)) {
        wh->op = ">";
    } else if (match(TokenType::LESS_THAN)) {
        wh->op = "<";
    } else {
        throw ParseError("Expected comparison operator (=, >, <, >=, <=) in WHERE clause");
    }

    if (current().type == TokenType::STRING_LIT  ||
        current().type == TokenType::INTEGER_LIT ||
        current().type == TokenType::DECIMAL_LIT) {
        wh->value = advance().value;
    } else if (current().type == TokenType::KEYWORD && current().value == "NULL") {
        wh->value = "NULL"; advance();
    } else {
        throw ParseError("Expected value in WHERE clause");
    }

    /* Reject AND / OR */
    if (!at_end() && current().type == TokenType::KEYWORD &&
        (current().value == "AND" || current().value == "OR"))
        throw ParseError("Multiple WHERE conditions (AND/OR) are not supported");

    return wh;
}

/* ------------------------------------------------------------------ */
/*  JOIN                                                              */
/* ------------------------------------------------------------------ */

std::unique_ptr<JoinClause> Parser::parse_join(const std::string &left_table) {
    expect_keyword("INNER", "Expected INNER");
    expect_keyword("JOIN", "Expected JOIN after INNER");

    auto jn = std::make_unique<JoinClause>();

    if (current().type != TokenType::IDENTIFIER)
        throw ParseError("Expected table name after JOIN");
    jn->join_table = advance().value;

    expect_keyword("ON", "Expected ON after JOIN table");

    /* left_table.col = right_table.col */
    std::string t1 = advance().value;
    expect(TokenType::DOT, "Expected '.' in join condition");
    std::string c1 = advance().value;
    expect(TokenType::EQUALS, "Expected '=' in join condition");
    std::string t2 = advance().value;
    expect(TokenType::DOT, "Expected '.' in join condition");
    std::string c2 = advance().value;

    jn->left_table   = t1;
    jn->left_column  = c1;
    jn->right_table  = t2;
    jn->right_column = c2;

    return jn;
}

/* ------------------------------------------------------------------ */
/*  SELECT                                                            */
/* ------------------------------------------------------------------ */

std::unique_ptr<Statement> Parser::parse_select() {
    expect_keyword("SELECT", "Expected SELECT");

    auto stmt = std::make_unique<Statement>();
    stmt->type = StmtType::SELECT;
    stmt->select = std::make_unique<SelectStmt>();

    if (match(TokenType::STAR)) {
        stmt->select->select_all = true;
    } else {
        while (true) {
            if (current().type != TokenType::IDENTIFIER &&
                current().type != TokenType::KEYWORD)
                throw ParseError("Expected column name in SELECT");

            std::string first = advance().value;
            if (!at_end() && current().type == TokenType::DOT) {
                advance();
                stmt->select->col_qualifiers.push_back(first);
                stmt->select->columns.push_back(advance().value);
            } else {
                stmt->select->col_qualifiers.push_back("");
                stmt->select->columns.push_back(first);
            }
            if (!match(TokenType::COMMA)) break;
        }
    }

    expect_keyword("FROM", "Expected FROM");
    if (current().type != TokenType::IDENTIFIER && current().type != TokenType::KEYWORD)
        throw ParseError("Expected table name after FROM");
    stmt->select->table_name = advance().value;

    /* Optional INNER JOIN */
    if (!at_end() && current().type == TokenType::KEYWORD && current().value == "INNER")
        stmt->select->join = parse_join(stmt->select->table_name);

    /* Optional WHERE */
    if (!at_end() && current().type == TokenType::KEYWORD && current().value == "WHERE")
        stmt->select->where = parse_where();

    /* Optional ORDER BY */
    if (!at_end() && current().type == TokenType::KEYWORD && current().value == "ORDER") {
        advance();
        expect_keyword("BY", "Expected BY after ORDER");
        if (current().type != TokenType::IDENTIFIER && current().type != TokenType::KEYWORD)
            throw ParseError("Expected column name after ORDER BY");
        std::string ob_first = advance().value;
        if (!at_end() && current().type == TokenType::DOT) {
            advance();
            stmt->select->order_by_qualifier = ob_first;
            stmt->select->order_by_column = advance().value;
        } else {
            stmt->select->order_by_column = ob_first;
        }
        /* Optional ASC/DESC */
        if (!at_end() && current().type == TokenType::KEYWORD) {
            if (current().value == "ASC") { advance(); stmt->select->order_by_asc = true; }
            else if (current().value == "DESC") { advance(); stmt->select->order_by_asc = false; }
        }
    }

    match(TokenType::SEMICOLON);
    return stmt;
}

} // namespace flexql
