#include "digger/digger.hpp"
#include "common/json_utils.hpp"
#include "digger/scalar_parser.hpp"
#include <optional>
#include <string>
#include <vector>

namespace digger {

namespace {

struct BuildFrame {
  jsoncons::json node;
  bool is_map{false};
  bool expecting_key{false};
  std::optional<std::string> pending_key;
  std::string key_in_parent;
};

jsoncons::json make_container(bool as_map) {
  if (as_map) {
    return jsoncons::json::object();
  }
  return jsoncons::json::array();
}

void flush_top_frame(std::vector<BuildFrame> &frames) {
  if (frames.size() <= 1) {
    return;
  }
  BuildFrame child = std::move(frames.back());
  frames.pop_back();
  BuildFrame &parent = frames.back();
  if (parent.node.is_array()) {
    parent.node.push_back(std::move(child.node));
  } else if (parent.node.is_object()) {
    std::string key = xsel::common::next_unique_key(
        parent.node,
        child.key_in_parent.empty() ? "_item" : child.key_in_parent);
    parent.node.insert_or_assign(std::move(key), std::move(child.node));
  }
}

void bump_overflow(size_t &overflow_depth, size_t &virtual_depth,
                   ParseDiagnostics *diag) {
  ++overflow_depth;
  ++virtual_depth;
  if (diag != nullptr) {
    ++diag->depth_overflows;
  }
}

void handle_start(const Token &token, std::vector<BuildFrame> &frames,
                  size_t &virtual_depth, size_t &overflow_depth,
                  ParseDiagnostics *diag) {
  if (overflow_depth > 0 || frames.size() >= MAX_PARSE_DEPTH) {
    bump_overflow(overflow_depth, virtual_depth, diag);
    return;
  }

  const char start_char = token.text.empty() ? '{' : token.text.front();
  const bool child_is_map = (start_char == '{');
  BuildFrame &top = frames.back();

  if (top.node.is_null()) {
    top.node = make_container(child_is_map);
    top.is_map = child_is_map;
    top.expecting_key = child_is_map;
    top.pending_key.reset();
    ++virtual_depth;
    return;
  }

  if (top.node.is_array()) {
    frames.push_back({make_container(child_is_map), child_is_map, child_is_map,
                      std::nullopt, ""});
    ++virtual_depth;
    return;
  }

  if (top.node.is_object()) {
    if (!top.pending_key.has_value()) {
      if (frames.size() == 1 && child_is_map) {
        top.is_map = true;
        top.expecting_key = true;
        ++virtual_depth;
        return;
      }
      bump_overflow(overflow_depth, virtual_depth, diag);
      return;
    }
    std::string key =
        xsel::common::next_unique_key(top.node, *top.pending_key);
    top.pending_key.reset();
    top.expecting_key = true;
    frames.push_back({make_container(child_is_map), child_is_map, child_is_map,
                      std::nullopt, std::move(key)});
    ++virtual_depth;
    return;
  }

  bump_overflow(overflow_depth, virtual_depth, diag);
}

void handle_scalar(Token &token, BuildFrame &top) {
  if (top.node.is_null()) {
    top.node = jsoncons::json::object();
    top.is_map = true;
    top.expecting_key = true;
  }

  if (top.is_map && top.node.is_object()) {
    if (top.expecting_key) {
      top.pending_key = std::move(token.text);
      top.expecting_key = false;
    } else if (top.pending_key.has_value()) {
      std::string key =
          xsel::common::next_unique_key(top.node, *top.pending_key);
      top.pending_key.reset();
      top.node.insert_or_assign(std::move(key), parse_scalar(token));
      top.expecting_key = true;
    } else {
      std::string key = xsel::common::next_unique_key(top.node, "_value");
      top.node.insert_or_assign(std::move(key), parse_scalar(token));
      top.expecting_key = true;
    }
    return;
  }

  if (top.node.is_array()) {
    top.node.push_back(parse_scalar(token));
    top.expecting_key = false;
    return;
  }
}

void handle_operator(const Token &token, BuildFrame &top) {
  if (!top.is_map) {
    return;
  }
  if (token.text == "=" || token.text == ":") {
    top.expecting_key = false;
  } else if (token.text == "," || token.text == ";") {
    top.pending_key.reset();
    top.expecting_key = true;
  }
}

void build_json_from_tokens(TokenParser::token_vector &tokens,
                            jsoncons::json &out, ParseDiagnostics *diag) {
  std::vector<BuildFrame> frames;
  frames.reserve(16);
  const bool root_is_map = out.is_object();
  frames.push_back({std::move(out), root_is_map, root_is_map, std::nullopt, ""});

  size_t virtual_depth = 1;
  size_t overflow_depth = 0;

  for (Token &token : tokens) {
    if (frames.empty()) {
      break;
    }
    switch (token.type) {
    case TokenType::Start:
      handle_start(token, frames, virtual_depth, overflow_depth, diag);
      break;
    case TokenType::Identifier:
    case TokenType::String:
    case TokenType::Number:
      if (overflow_depth == 0) {
        handle_scalar(token, frames.back());
      }
      break;
    case TokenType::Operator:
      if (overflow_depth == 0) {
        handle_operator(token, frames.back());
      }
      break;
    case TokenType::End:
      if (overflow_depth > 0) {
        --overflow_depth;
        --virtual_depth;
        break;
      }
      if (virtual_depth <= 1) {
        while (frames.size() > 1) {
          flush_top_frame(frames);
        }
        out = std::move(frames.front().node);
        return;
      }
      flush_top_frame(frames);
      --virtual_depth;
      break;
    }
  }

  if (diag != nullptr && frames.size() > 1) {
    diag->unclosed_frames += frames.size() - 1;
  }
  while (frames.size() > 1) {
    flush_top_frame(frames);
  }
  out = std::move(frames.front().node);
}

} // namespace

jsoncons::json parse_object(std::string_view source, bool simplify) {
  jsoncons::json out = jsoncons::json::null();
  parse_object_into(source, out, simplify);
  return out;
}

void parse_object_into(std::string_view source, jsoncons::json &out,
                       bool simplify) {
  parse_object_into(source, out, ParseOptions{simplify, 0}, nullptr);
}

void parse_object_into(std::string_view source, jsoncons::json &out,
                       ParseOptions opts, ParseDiagnostics *diag) {
  if (diag != nullptr) {
    *diag = ParseDiagnostics{};
    diag->bytes_scanned = source.size();
  }
  TokenParser::token_vector tokens;
  bool limit_exceeded = false;
  if (opts.simplify) {
    const size_t est = source.size() / 4;
    tokens.reserve(opts.max_tokens > 0 ? std::min(est, opts.max_tokens)
                                         : std::min<size_t>(est, 4096));
    SimplifyState state;
    state.max_tokens = opts.max_tokens;
    tokenize_and_simplify(source, tokens, 0, &state);
    limit_exceeded = state.limit_exceeded;
    if (diag != nullptr) {
      diag->tokens_processed = state.tokens_emitted;
      diag->depth_overflows += state.depth_overflows;
      diag->token_limit_exceeded = limit_exceeded;
    }
  } else {
    TokenParser parser;
    tokens = parser.parse(source, opts.max_tokens, &limit_exceeded);
    if (diag != nullptr) {
      diag->tokens_processed = tokens.size();
      diag->token_limit_exceeded = limit_exceeded;
    }
  }
  if (limit_exceeded) {
    out = jsoncons::json::null();
    return;
  }
  build_json_from_tokens(tokens, out, diag);
}

} // namespace digger
