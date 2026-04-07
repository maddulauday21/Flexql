#ifndef FLEXQL_TOKENIZER_H
#define FLEXQL_TOKENIZER_H

#include <string>
#include <vector>

namespace flexql {

enum class TokenType {
    KEYWORD,      // CREATE, TABLE, INSERT, INTO, VALUES, SELECT, FROM, WHERE, INNER, JOIN, ON, PRIMARY, KEY, NOT, NULL_KW, INT_KW, DECIMAL_KW, VARCHAR_KW, DATETIME_KW, TEXT_KW, AND, OR, IF, EXISTS, DELETE, ORDER, BY
    IDENTIFIER,   // table/column names
    INTEGER_LIT,  // integer literal
    DECIMAL_LIT,  // decimal literal
    STRING_LIT,   // 'string'
    COMMA,        // ,
    LPAREN,       // (
    RPAREN,       // )
    SEMICOLON,    // ;
    STAR,         // *
    DOT,          // .
    EQUALS,       // =
    GREATER_THAN, // >
    LESS_THAN,    // <
    GREATER_EQUAL,// >=
    LESS_EQUAL,   // <=
    END_OF_INPUT
};

struct Token {
    TokenType   type;
    std::string value; // upper-cased for keywords, original for others
    int         line = 0;
    int         col  = 0;
};

class Tokenizer {
public:
    explicit Tokenizer(const std::string &input);
    std::vector<Token> tokenize();

private:
    std::string input_;
    size_t      pos_ = 0;
    int         line_ = 1;
    int         col_  = 1;

    char peek() const;
    char advance();
    void skip_whitespace();
    Token read_string();
    Token read_number();
    Token read_identifier_or_keyword();
};

} // namespace flexql

#endif // FLEXQL_TOKENIZER_H
