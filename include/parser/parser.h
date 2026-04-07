#ifndef FLEXQL_PARSER_H
#define FLEXQL_PARSER_H

#include "parser/tokenizer.h"
#include "parser/ast.h"
#include <memory>
#include <string>
#include <vector>
#include <stdexcept>

namespace flexql {

class ParseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class Parser {
public:
    explicit Parser(const std::vector<Token> &tokens);

    /* Parse the token stream into a Statement. Throws ParseError on failure. */
    std::unique_ptr<Statement> parse();

private:
    const std::vector<Token> &tokens_;
    size_t pos_ = 0;

    const Token &current() const;
    const Token &peek_next() const;
    bool at_end() const;
    const Token &advance();
    bool match(TokenType type);
    bool match_keyword(const std::string &kw);
    void expect(TokenType type, const std::string &msg);
    void expect_keyword(const std::string &kw, const std::string &msg);

    std::unique_ptr<Statement> parse_create();
    std::unique_ptr<Statement> parse_insert();
    std::unique_ptr<Statement> parse_select();
    std::unique_ptr<Statement> parse_delete();

    ColumnDef parse_column_def();
    ColumnType parse_column_type();
    std::unique_ptr<WhereClause> parse_where();
    std::unique_ptr<JoinClause> parse_join(const std::string &left_table);
};

} // namespace flexql

#endif // FLEXQL_PARSER_H
