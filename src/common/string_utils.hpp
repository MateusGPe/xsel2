#pragma once

#include "common/utf.hpp"
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xsel::common {

/// Trims leading and trailing ASCII whitespace, returning a view.
[[nodiscard]] constexpr std::string_view
trim_ws_sv(std::string_view sv) noexcept {
  auto is_ws = [](unsigned char c) constexpr noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
           c == '\v';
  };
  while (!sv.empty() && is_ws(static_cast<unsigned char>(sv.front()))) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && is_ws(static_cast<unsigned char>(sv.back()))) {
    sv.remove_suffix(1);
  }
  return sv;
}

/// Trims leading and trailing ASCII whitespace, returning a std::string.
[[nodiscard]] inline std::string trim_ws(std::string_view sv) {
  return std::string(trim_ws_sv(sv));
}

/// Reverses a UTF-8 string by codepoint spans, preserving multi-byte sequences.
[[nodiscard]] inline std::string reverse_utf8(std::string_view v) {
  if (v.size() <= 1) {
    return std::string(v);
  }
  std::vector<std::pair<size_t, size_t>> spans;
  spans.reserve(v.size());
  size_t i = 0;
  while (i < v.size()) {
    const unsigned char b = static_cast<unsigned char>(v[i]);
    size_t len = 1;
    if ((b & 0x80) == 0) {
      len = 1;
    } else if ((b & 0xE0) == 0xC0) {
      len = 2;
    } else if ((b & 0xF0) == 0xE0) {
      len = 3;
    } else if ((b & 0xF8) == 0xF0) {
      len = 4;
    }
    if (i + len > v.size()) {
      len = v.size() - i;
    }
    spans.emplace_back(i, len);
    i += len;
  }
  std::string out;
  out.reserve(v.size());
  for (auto it = spans.rbegin(); it != spans.rend(); ++it) {
    out.append(v, it->first, it->second);
  }
  return out;
}

/// Appends a Unicode codepoint as UTF-8 bytes using `utf8_encode`.
[[nodiscard]] inline bool append_utf8_codepoint(uint32_t cp, std::string &out) {
  if (cp > 0x10FFFF) {
    return false;
  }
  char buf[4];
  size_t len = 0;
  if (utf8_encode(static_cast<int32_t>(cp), buf, &len) != 0) {
    return false;
  }
  out.append(buf, len);
  return true;
}

/// Strips C/JS-style `//` and `/* ... */` comments while preserving string
/// literals (`"..."` and `'...'`). When `preserve_newlines` is true, newlines
/// inside stripped comments are retained so line numbers remain accurate.
[[nodiscard]] inline std::string strip_c_comments(std::string_view src,
                                                  bool multiline = true,
                                                  bool single_line = true,
                                                  bool preserve_newlines = false) {
  std::string out;
  out.reserve(src.size());
  char quote = '\0';
  for (size_t i = 0; i < src.size(); ++i) {
    const char c = src[i];
    if (quote != '\0') {
      out.push_back(c);
      if (c == '\\' && i + 1 < src.size()) {
        out.push_back(src[++i]);
      } else if (c == quote) {
        quote = '\0';
      }
      continue;
    }
    if (c == '"' || c == '\'') {
      quote = c;
      out.push_back(c);
    } else if (c == '/' && i + 1 < src.size()) {
      if (single_line && src[i + 1] == '/') {
        i += 2;
        while (i < src.size() && src[i] != '\n') {
          ++i;
        }
        if (i < src.size() && src[i] == '\n') {
          if (preserve_newlines) {
            out.push_back('\n');
          } else {
            --i; // Let outer loop or next iteration handle '\n' if needed
          }
        }
      } else if (multiline && src[i + 1] == '*') {
        i += 2;
        while (i + 1 < src.size() && !(src[i] == '*' && src[i + 1] == '/')) {
          if (preserve_newlines && src[i] == '\n') {
            out.push_back('\n');
          }
          ++i;
        }
        if (i + 1 < src.size()) {
          ++i;
        } else {
          break;
        }
      } else {
        out.push_back(c);
      }
    } else {
      out.push_back(c);
    }
  }
  return out;
}

} // namespace xsel::common
