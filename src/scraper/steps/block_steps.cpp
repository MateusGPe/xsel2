#include "scraper/steps/block_steps.hpp"
#include "common/json_utils.hpp"
#include "digger/digger.hpp"
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace scraper {

namespace {

bool is_ident_start(char c) noexcept {
  const auto uc = static_cast<unsigned char>(c);
  return std::isalpha(uc) != 0 || c == '_' || c == '$';
}

bool is_ident_continue(char c) noexcept {
  const auto uc = static_cast<unsigned char>(c);
  return std::isalnum(uc) != 0 || c == '_' || c == '$';
}

bool is_regex_preceding_keyword(std::string_view word) noexcept {
  return word == "return" || word == "typeof" || word == "void" ||
         word == "delete" || word == "throw" || word == "case" ||
         word == "in" || word == "of" || word == "await" ||
         word == "yield" || word == "else" || word == "do" || word == "new";
}

class JsScanCursor {
public:
  JsScanCursor(std::string_view content, size_t max_bytes)
      : s_(content),
        scan_end_(max_bytes > 0 ? std::min(content.size(), max_bytes)
                                : content.size()),
        has_cap_(max_bytes > 0 && content.size() > max_bytes) {}

  [[nodiscard]] bool eof() const noexcept { return pos_ >= scan_end_; }
  [[nodiscard]] bool limit_hit() const noexcept { return has_cap_ && eof(); }
  [[nodiscard]] size_t pos() const noexcept { return pos_; }
  [[nodiscard]] size_t bytes_scanned() const noexcept {
    return std::min(pos_, s_.size());
  }
  [[nodiscard]] char peek() const noexcept { return s_[pos_]; }
  [[nodiscard]] bool is_closing_template_expr() const noexcept {
    return !template_depths_.empty() && template_depths_.back() == 0 &&
           !eof() && s_[pos_] == '}';
  }
  [[nodiscard]] bool starts_with(std::string_view sv) const noexcept {
    return pos_ + sv.size() <= scan_end_ && s_.substr(pos_, sv.size()) == sv;
  }

  void set_pos(size_t p) noexcept { pos_ = std::min(p, scan_end_); }

  // Advances past whitespace, comments, string/template literals, or regex
  // literals. Returns true if the cursor advanced over non-code trivia/literal.
  bool skip_non_code() {
    if (eof()) {
      return false;
    }
    const char c = s_[pos_];
    if (std::isspace(static_cast<unsigned char>(c)) != 0) {
      ++pos_;
      return true;
    }
    if (c == '"' || c == '\'') {
      skip_quoted(c);
      can_start_regex_ = false;
      return true;
    }
    if (c == '`') {
      ++pos_;
      skip_template_body();
      return true;
    }
    if (c == '/' && pos_ + 1 < scan_end_) {
      const char next = s_[pos_ + 1];
      if (next == '/') {
        const size_t nl = s_.find('\n', pos_ + 2);
        pos_ = (nl == std::string_view::npos || nl >= scan_end_) ? scan_end_
                                                                 : nl + 1;
        return true;
      }
      if (next == '*') {
        const size_t end = s_.find("*/", pos_ + 2);
        pos_ = (end == std::string_view::npos || end + 2 > scan_end_)
                   ? scan_end_
                   : end + 2;
        return true;
      }
      if (can_start_regex_) {
        skip_regex_literal();
        can_start_regex_ = false;
        return true;
      }
    }
    return false;
  }

  // Advances over one code character (or identifier/number token) and updates
  // regex-vs-division context and template ${...} interpolation depth.
  void advance_code_token() {
    if (eof()) {
      return;
    }
    const char c = s_[pos_];
    if (!template_depths_.empty()) {
      if (c == '{') {
        ++template_depths_.back();
      } else if (c == '}') {
        if (template_depths_.back() == 0) {
          template_depths_.pop_back();
          ++pos_;
          skip_template_body();
          return;
        }
        --template_depths_.back();
      }
    }

    if (is_ident_start(c)) {
      const size_t start = pos_;
      while (pos_ < scan_end_ && is_ident_continue(s_[pos_])) {
        ++pos_;
      }
      can_start_regex_ =
          is_regex_preceding_keyword(s_.substr(start, pos_ - start));
      return;
    }

    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
      while (pos_ < scan_end_ &&
             (is_ident_continue(s_[pos_]) || s_[pos_] == '.')) {
        ++pos_;
      }
      can_start_regex_ = false;
      return;
    }

    if ((c == '+' || c == '-') && pos_ + 1 < scan_end_ &&
        s_[pos_ + 1] == c) {
      pos_ += 2;
      can_start_regex_ = false;
      return;
    }

    ++pos_;
    can_start_regex_ = (c != ')' && c != ']' && c != '}');
  }

private:
  void skip_quoted(char quote) {
    ++pos_;
    while (pos_ < scan_end_) {
      const char c = s_[pos_++];
      if (c == '\\' && pos_ < scan_end_) {
        ++pos_;
      } else if (c == quote) {
        break;
      }
    }
  }

  void skip_template_body() {
    while (pos_ < scan_end_) {
      const char c = s_[pos_++];
      if (c == '\\' && pos_ < scan_end_) {
        ++pos_;
      } else if (c == '`') {
        can_start_regex_ = false;
        return;
      } else if (c == '$' && pos_ < scan_end_ && s_[pos_] == '{') {
        ++pos_;
        template_depths_.push_back(0);
        can_start_regex_ = true;
        return;
      }
    }
    can_start_regex_ = false;
  }

  void skip_regex_literal() {
    ++pos_; // skip opening '/'
    bool in_char_class = false;
    while (pos_ < scan_end_) {
      const char c = s_[pos_++];
      if (c == '\\' && pos_ < scan_end_) {
        ++pos_;
      } else if (c == '[' && !in_char_class) {
        in_char_class = true;
      } else if (c == ']' && in_char_class) {
        in_char_class = false;
      } else if (c == '/' && !in_char_class) {
        while (pos_ < scan_end_ &&
               std::isalpha(static_cast<unsigned char>(s_[pos_])) != 0) {
          ++pos_;
        }
        return;
      } else if (c == '\n' || c == '\r') {
        return;
      }
    }
  }

  std::string_view s_;
  size_t scan_end_;
  bool has_cap_;
  size_t pos_ = 0;
  bool can_start_regex_ = true;
  std::vector<int> template_depths_;
};

std::string extract_block_with_metrics(std::string_view content,
                                       std::string_view prefix, bool strict,
                                       ExecutionContext &ctx) {
  auto res = detail::block_seeker_extract_with_status(content, prefix,
                                                      ctx.max_scan_bytes);
  if (ctx.metrics != nullptr) {
    ++ctx.metrics->js_block_attempts;
    ctx.metrics->bytes_scanned += res.bytes_scanned;
    switch (res.status) {
    case BlockStatus::Ok:
      ++ctx.metrics->js_block_hits;
      break;
    case BlockStatus::PrefixNotFound:
    case BlockStatus::NoOpeningDelimiter:
      ++ctx.metrics->js_block_prefix_misses;
      break;
    case BlockStatus::UnbalancedBlock:
      ++ctx.metrics->js_block_unbalanced;
      break;
    case BlockStatus::ScanLimitExceeded:
      ++ctx.metrics->js_block_limit_exceeded;
      break;
    }
  }

  if (res.status != BlockStatus::Ok && strict) {
    const std::string label =
        prefix.empty() ? "<unprefixed>" : std::string(prefix);
    switch (res.status) {
    case BlockStatus::PrefixNotFound:
      throw std::runtime_error("js_block: prefix not found: " + label);
    case BlockStatus::NoOpeningDelimiter:
      throw std::runtime_error("js_block: no opening delimiter after prefix: " +
                               label);
    case BlockStatus::UnbalancedBlock:
      throw std::runtime_error("js_block: unbalanced/truncated block for: " +
                               label);
    case BlockStatus::ScanLimitExceeded:
      throw std::runtime_error("js_block: max_scan_bytes exceeded for: " +
                               label);
    case BlockStatus::Ok:
      break;
    }
  }
  return res.block;
}

} // namespace

namespace detail {

BlockExtractResult block_seeker_extract_with_status(std::string_view content,
                                                    std::string_view prefix,
                                                    size_t max_scan_bytes) {
  JsScanCursor cursor(content, max_scan_bytes);

  if (!prefix.empty()) {
    bool found = false;
    while (!cursor.eof()) {
      if (cursor.starts_with(prefix)) {
        cursor.set_pos(cursor.pos() + prefix.size());
        found = true;
        break;
      }
      if (!cursor.skip_non_code()) {
        cursor.advance_code_token();
      }
    }
    if (!found) {
      return {{},
              cursor.limit_hit() ? BlockStatus::ScanLimitExceeded
                                 : BlockStatus::PrefixNotFound,
              cursor.bytes_scanned()};
    }
  }

  size_t open_pos = std::string_view::npos;
  char open_ch = '\0';
  char close_ch = '\0';
  while (!cursor.eof()) {
    if (cursor.skip_non_code()) {
      continue;
    }
    const char c = cursor.peek();
    if (c == '{' || c == '[' || c == '(') {
      open_pos = cursor.pos();
      open_ch = c;
      close_ch = (c == '{') ? '}' : (c == '[') ? ']' : ')';
      break;
    }
    cursor.advance_code_token();
  }
  if (open_pos == std::string_view::npos) {
    return {{},
            cursor.limit_hit() ? BlockStatus::ScanLimitExceeded
                               : BlockStatus::NoOpeningDelimiter,
            cursor.bytes_scanned()};
  }

  int depth = 0;
  while (!cursor.eof()) {
    if (cursor.skip_non_code()) {
      continue;
    }
    if (cursor.is_closing_template_expr()) {
      cursor.advance_code_token();
      continue;
    }
    const char c = cursor.peek();
    if (c == open_ch) {
      ++depth;
    } else if (c == close_ch) {
      --depth;
      if (depth == 0) {
        const size_t end_pos = cursor.pos();
        return {std::string(content.substr(open_pos, end_pos - open_pos + 1)),
                BlockStatus::Ok, end_pos + 1};
      }
    }
    cursor.advance_code_token();
  }

  return {{},
          cursor.limit_hit() ? BlockStatus::ScanLimitExceeded
                             : BlockStatus::UnbalancedBlock,
          cursor.bytes_scanned()};
}

std::string block_seeker_extract(std::string_view content,
                                 std::string_view prefix) {
  return block_seeker_extract_with_status(content, prefix, 0).block;
}

jsoncons::json parse_js_with_metrics(std::string_view source, bool simplify,
                                     bool strict, bool allow_empty,
                                     ExecutionContext &ctx) {
  jsoncons::json parsed = jsoncons::json::null();
  digger::ParseDiagnostics diag;
  digger::parse_object_into(source, parsed,
                            digger::ParseOptions{simplify, ctx.max_digger_tokens},
                            &diag);

  if (ctx.metrics != nullptr) {
    ++ctx.metrics->parse_js_attempts;
    ctx.metrics->bytes_scanned += diag.bytes_scanned;
    if (diag.token_limit_exceeded) {
      ++ctx.metrics->parse_js_limit_exceeded;
    }
    if (diag.unclosed_frames > 0) {
      ++ctx.metrics->parse_js_partial;
    }
    if (diag.depth_overflows > 0) {
      ++ctx.metrics->parse_js_depth_overflows;
    }
    if (xsel::common::is_empty_json(parsed)) {
      ++ctx.metrics->parse_js_empty;
    }
  }

  if (strict) {
    if (diag.token_limit_exceeded) {
      throw std::runtime_error("parse_js: max_digger_tokens exceeded");
    }
    if (diag.depth_overflows > 0) {
      throw std::runtime_error("parse_js: MAX_PARSE_DEPTH overflow");
    }
    if (diag.unclosed_frames > 0) {
      throw std::runtime_error(
          "parse_js: partial/unclosed structure detected");
    }
    if (xsel::common::is_empty_json(parsed) && !allow_empty) {
      throw std::runtime_error("parse_js: empty parsed result");
    }
  }

  return parsed;
}

} // namespace detail

void BlockSeekerStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void BlockSeekerStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &, ExecutionContext &ctx) {
  const bool is_strict = strict_ || ctx.strict_js;
  std::vector<std::string> out;
  out.reserve(values.size());
  for (const auto &v : values) {
    std::string block =
        extract_block_with_metrics(v, prefix_str_, is_strict, ctx);
    if (!block.empty()) {
      out.push_back(std::move(block));
    }
  }
  values = std::move(out);
}

void ParseStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void ParseStep::apply(Node, std::vector<std::string> &values,
                      jsoncons::json &dict, ExecutionContext &ctx) {
  const bool is_strict = strict_ || ctx.strict_js;
  if (values.empty()) {
    if (is_strict) {
      throw std::runtime_error("parse_js: no input values to parse");
    }
    return;
  }

  std::string combined;
  size_t total_len = values.size() > 0 ? values.size() - 1 : 0;
  for (const auto &v : values) {
    total_len += v.size();
  }
  combined.reserve(total_len);
  for (size_t i = 0; i < values.size(); ++i) {
    if (i > 0) {
      combined.push_back('\n');
    }
    combined.append(values[i]);
  }
  values.clear();

  jsoncons::json parsed = detail::parse_js_with_metrics(
      combined, simplify_, is_strict, opts_.allow_empty, ctx);
  if (xsel::common::is_empty_json(parsed) && !opts_.allow_empty) {
    return;
  }

  if (objname_.empty()) {
    merge_into(dict, std::move(parsed), opts_.mode);
  } else {
    insert_into_json(dict, objname_, std::move(parsed), opts_);
  }
}

void BlockParserStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void BlockParserStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &dict, ExecutionContext &ctx) {
  const bool is_strict = strict_ || ctx.strict_js;
  jsoncons::json combined = jsoncons::json::object();

  for (const auto &v : values) {
    for (const auto &[prefix, target_key] : entries_) {
      std::string block =
          extract_block_with_metrics(v, prefix, is_strict, ctx);
      if (block.empty()) {
        continue;
      }
      jsoncons::json parsed =
          detail::parse_js_with_metrics(block, true, is_strict, false, ctx);
      if (!xsel::common::is_empty_json(parsed)) {
        insert_into_json(combined, target_key, std::move(parsed),
                         InsertOptions{InsertMode::Merge, false, true});
      }
    }
  }

  values.clear();
  if (!combined.empty()) {
    merge_into(dict, std::move(combined));
  }
}

} // namespace scraper
