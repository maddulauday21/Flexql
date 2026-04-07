#include "parser/tokenizer.h"
#include <cctype>
#include <algorithm>
#include <unordered_set>

namespace flexql {

static const std::unordered_set<std::string> KEYWORDS = {
    "CREATE", "TABLE", "INSERT", "INTO", "VALUES",
    "SELECT", "FROM", "WHERE", "INNER", "JOIN", "ON",
    "PRIMARY", "KEY", "NOT", "NULL",
    "INT", "DECIMAL", "VARCHAR", "DATETIME", "TEXT",
    "AND", "OR", "TTL",
    "IF", "EXISTS", "DELETE", "ORDER", "BY", "ASC", "DESC"
};

Tokenizer::Tokenizer(const std::string &input) : input_(input) {}

char Tokenizer::peek() const {
    return pos_ < input_.size() ? input_[pos_] : '\0';
}

char Tokenizer::advance() {
    char c = input_[pos_++];
    if (c == '\n') { ++line_; col_ = 1; } else { ++col_; }
    return c;
}

void Tokenizer::skip_whitespace() {
    while (pos_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[pos_])))
        advance();
}

Token Tokenizer::read_string() {
    int sl = line_, sc = col_;
    advance(); // skip opening '
    std::string val;
    while (pos_ < input_.size() && input_[pos_] != '\'') {
        if (input_[pos_] == '\\' && pos_ + 1 < input_.size()) {
            advance();
            val += advance();
        } else {
            val += advance();
        }
    }
    if (pos_ < input_.size()) advance(); // skip closing '
    return {TokenType::STRING_LIT, val, sl, sc};
}

Token Tokenizer::read_number() {
    int sl = line_, sc = col_;
    std::string val;
    bool has_dot = false;
    if (peek() == '-') val += advance();
    while (pos_ < input_.size() &&
           (std::isdigit(static_cast<unsigned char>(input_[pos_])) || input_[pos_] == '.')) {
        if (input_[pos_] == '.') {
            if (has_dot) break;
            has_dot = true;
        }
        val += advance();
    }
    return {has_dot ? TokenType::DECIMAL_LIT : TokenType::INTEGER_LIT, val, sl, sc};
}

Token Tokenizer::read_identifier_or_keyword() {
    int sl = line_, sc = col_;
    std::string val;
    while (pos_ < input_.size() &&
           (std::isalnum(static_cast<unsigned char>(input_[pos_])) || input_[pos_] == '_'))
        val += advance();

    std::string upper = val;
    for (auto &c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    if (KEYWORDS.count(upper))
        return {TokenType::KEYWORD, upper, sl, sc};
    return {TokenType::IDENTIFIER, val, sl, sc};
}

std::vector<Token> Tokenizer::tokenize() {
    std::vector<Token> tokens;

    while (pos_ < input_.size()) {
        skip_whitespace();
        if (pos_ >= input_.size()) break;

        char c = peek();
        int sl = line_, sc = col_;

        if (c == '\'') {
            tokens.push_back(read_string());
        } else if (std::isdigit(static_cast<unsigned char>(c)) ||
                   (c == '-' && pos_ + 1 < input_.size() &&
                    std::isdigit(static_cast<unsigned char>(input_[pos_ + 1])))) {
            tokens.push_back(read_number());
        } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            tokens.push_back(read_identifier_or_keyword());
        } else {
            advance();
            switch (c) {
                case ',': tokens.push_back({TokenType::COMMA,     ",", sl, sc}); break;
                case '(': tokens.push_back({TokenType::LPAREN,    "(", sl, sc}); break;
                case ')': tokens.push_back({TokenType::RPAREN,    ")", sl, sc}); break;
                case ';': tokens.push_back({TokenType::SEMICOLON, ";", sl, sc}); break;
                case '*': tokens.push_back({TokenType::STAR,      "*", sl, sc}); break;
                case '.': tokens.push_back({TokenType::DOT,       ".", sl, sc}); break;
                case '=': tokens.push_back({TokenType::EQUALS,    "=", sl, sc}); break;
                case '>': {
                    if (pos_ < input_.size() && input_[pos_] == '=') {
                        advance();
                        tokens.push_back({TokenType::GREATER_EQUAL, ">=", sl, sc});
                    } else {
                        tokens.push_back({TokenType::GREATER_THAN, ">", sl, sc});
                    }
                    break;
                }
                case '<': {
                    if (pos_ < input_.size() && input_[pos_] == '=') {
                        advance();
                        tokens.push_back({TokenType::LESS_EQUAL, "<=", sl, sc});
                    } else {
                        tokens.push_back({TokenType::LESS_THAN, "<", sl, sc});
                    }
                    break;
                }
                default: break; // skip unknown
            }
        }
    }

    tokens.push_back({TokenType::END_OF_INPUT, "", line_, col_});
    return tokens;
}

} // namespace flexql
