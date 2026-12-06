#include "scraper/dsl/lexer.hpp"
#include <cctype>
#include <stdexcept>

namespace scraper::dsl {

char Lexer::peek() const noexcept {
  return pos_ < src_.size() ? src_[pos_] : '\0';
}

char Lexer::advance() noexcept {
  const char c = peek();
  if (c == '\n') {
    ++line_;
    col_ = 1;
  } else {
    ++col_;
  }
  if (pos_ < src_.size()) {
    ++pos_;
  }
  return c;
}

void Lexer::skip_whitespace_and_comments() noexcept {
  while (pos_ < src_.size()) {
    const char c = peek();
    if (std::isspace(static_cast<unsigned char>(c))) {
      advance();
    } else if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '/') {
      while (pos_ < src_.size() && peek() != '\n') {
        advance();
      }
    } else if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '*') {
      advance();
      advance();
      while (pos_ < src_.size() &&
             !(peek() == '*' && pos_ + 1 < src_.size() &&
               src_[pos_ + 1] == '/')) {
        advance();
      }
      if (pos_ < src_.size()) {
        advance();
        advance();
      }
    } else if (c == '#') {
      while (pos_ < src_.size() && peek() != '\n') {
        advance();
      }
    } else {
      break;
    }
  }
}

Token Lexer::next_token() {
  skip_whitespace_and_comments();
  const int tok_line = line_;
  const int tok_col = col_;
  if (pos_ >= src_.size()) {
    return {Token::Type::END_OF_FILE, "", tok_line, tok_col};
  }

  const char c = peek();
  auto single = [&](Token::Type t, const char *lit) -> Token {
    advance();
    return {t, lit, tok_line, tok_col};
  };

  switch (c) {
  case ';':
    return single(Token::Type::SEMICOLON, ";");
  case ',':
    return single(Token::Type::COMMA, ",");
  case '.':
    return single(Token::Type::DOT, ".");
  case '(':
    return single(Token::Type::LPAREN, "(");
  case ')':
    return single(Token::Type::RPAREN, ")");
  case '{':
    return single(Token::Type::LBRACE, "{");
  case '}':
    return single(Token::Type::RBRACE, "}");
  case '[':
    return single(Token::Type::LBRACKET, "[");
  case ']':
    return single(Token::Type::RBRACKET, "]");
  case '=':
    return single(Token::Type::ASSIGN, "=");
  case '$':
    return single(Token::Type::DOLLAR, "$");
  case '@':
    return single(Token::Type::AT, "@");
  case ':':
    advance();
    if (peek() == '=') {
      advance();
      return {Token::Type::COLON_ASSIGN, ":=", tok_line, tok_col};
    }
    return {Token::Type::COLON, ":", tok_line, tok_col};
  case '|':
    advance();
    if (peek() == '>') {
      advance();
      return {Token::Type::PIPE, "|>", tok_line, tok_col};
    }
    return {Token::Type::PIPE, "|", tok_line, tok_col};
  default:
    break;
  }

  if (c == '?' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '?') {
    advance();
    advance();
    return {Token::Type::DOUBLE_QUESTION, "??", tok_line, tok_col};
  }
  if (c == '-' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '>') {
    advance();
    advance();
    return {Token::Type::ARROW, "->", tok_line, tok_col};
  }
  if (c == '>' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '>') {
    advance();
    advance();
    return {Token::Type::DOUBLE_ARROW, ">>", tok_line, tok_col};
  }

  if (c == '"' || c == '\'') {
    const char quote = advance();
    std::string val;
    std::vector<size_t> escaped_dollar_offsets;
    while (pos_ < src_.size() && peek() != quote) {
      if (peek() == '\\') {
        advance();
        if (pos_ < src_.size()) {
          const char esc = advance();
          switch (esc) {
          case 'n':
            val += '\n';
            break;
          case 't':
            val += '\t';
            break;
          case 'r':
            val += '\r';
            break;
          case '$':
            // Record escaped \$ offset so interpolate_string() keeps literal '$'
            escaped_dollar_offsets.push_back(val.size());
            val.push_back('$');
            break;
          default:
            val += esc;
            break;
          }
        }
      } else {
        val += advance();
      }
    }
    if (peek() != quote) {
      throw std::runtime_error("Unterminated string literal in DSL at line " +
                               std::to_string(tok_line));
    }
    advance();
    Token tok{Token::Type::STRING, std::move(val), tok_line, tok_col,
              std::move(escaped_dollar_offsets)};
    return tok;
  }

  if (std::isdigit(static_cast<unsigned char>(c)) ||
      (c == '-' && pos_ + 1 < src_.size() &&
       std::isdigit(static_cast<unsigned char>(src_[pos_ + 1])))) {
    const size_t start = pos_;
    bool is_float = false;
    if (c == '-') {
      advance();
    }
    while (pos_ < src_.size() &&
           std::isdigit(static_cast<unsigned char>(peek()))) {
      advance();
    }
    if (peek() == '.' && pos_ + 1 < src_.size() &&
        std::isdigit(static_cast<unsigned char>(src_[pos_ + 1]))) {
      is_float = true;
      advance();
      while (pos_ < src_.size() &&
             std::isdigit(static_cast<unsigned char>(peek()))) {
        advance();
      }
    }
    if (peek() == 'e' || peek() == 'E') {
      size_t exp_pos = pos_ + 1;
      if (exp_pos < src_.size() &&
          (src_[exp_pos] == '+' || src_[exp_pos] == '-')) {
        ++exp_pos;
      }
      if (exp_pos < src_.size() &&
          std::isdigit(static_cast<unsigned char>(src_[exp_pos]))) {
        is_float = true;
        advance(); // 'e' or 'E'
        if (peek() == '+' || peek() == '-') {
          advance();
        }
        while (pos_ < src_.size() &&
               std::isdigit(static_cast<unsigned char>(peek()))) {
          advance();
        }
      }
    }
    return {is_float ? Token::Type::FLOAT : Token::Type::NUMBER,
            src_.substr(start, pos_ - start), tok_line, tok_col};
  }

  if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
    const size_t start = pos_;
    while (pos_ < src_.size()) {
      const char ch = peek();
      if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_') {
        advance();
      } else {
        break;
      }
    }
    const std::string_view base_ident =
        std::string_view(src_).substr(start, pos_ - start);
    if (peek() == '.' && (base_ident == "Value" || base_ident == "Number")) {
      advance();
      while (pos_ < src_.size() &&
             (std::isalnum(static_cast<unsigned char>(peek())) ||
              peek() == '_')) {
        advance();
      }
    }
    std::string ident = src_.substr(start, pos_ - start);
    if (ident == "let") {
      return {Token::Type::LET, ident, tok_line, tok_col};
    }
    if (ident == "true" || ident == "false") {
      return {Token::Type::BOOL, ident, tok_line, tok_col};
    }
    if (ident == "null") {
      return {Token::Type::NULL_LIT, ident, tok_line, tok_col};
    }
    return {Token::Type::IDENTIFIER, std::move(ident), tok_line, tok_col};
  }

  throw std::runtime_error("Unexpected character in DSL at line " +
                           std::to_string(tok_line) + ": '" +
                           std::string(1, c) + "'");
}

} // namespace scraper::dsl
