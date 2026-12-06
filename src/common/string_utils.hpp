#pragma once

#include "common/hex_utils.hpp"
#include "common/utf.hpp"
#include <cctype>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace xsel::common {

/// Returns true for ASCII whitespace characters.
[[nodiscard]] constexpr bool is_ascii_ws(char ch) noexcept {
  const unsigned char c = static_cast<unsigned char>(ch);
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
         c == '\v';
}

/// Trims leading and trailing ASCII whitespace, returning a view.
[[nodiscard]] constexpr std::string_view
trim_ws_sv(std::string_view sv) noexcept {
  while (!sv.empty() && is_ascii_ws(sv.front())) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && is_ascii_ws(sv.back())) {
    sv.remove_suffix(1);
  }
  return sv;
}

// Reject rvalue std::string temporaries so the returned view cannot dangle.
template <typename T>
  requires std::same_as<std::remove_cvref_t<T>, std::string> &&
           (!std::is_lvalue_reference_v<T>)
constexpr std::string_view trim_ws_sv(T &&) noexcept = delete;

/// Trims leading and trailing ASCII whitespace, returning a std::string.
[[nodiscard]] inline std::string trim_ws(std::string_view sv) {
  return std::string(trim_ws_sv(sv));
}

/// Reverses a UTF-8 string by codepoint spans, preserving multi-byte sequences.
[[nodiscard]] inline std::string reverse_utf8(std::string_view v) {
  if (v.size() <= 1) {
    return std::string(v);
  }
  std::string out;
  out.reserve(v.size());
  size_t end = v.size();
  while (end > 0) {
    size_t start = end - 1;
    // Scan left over up to 3 UTF-8 continuation bytes (10xxxxxx).
    size_t cont = 0;
    while (start > 0 && cont < 3 &&
           (static_cast<unsigned char>(v[start]) & 0xC0u) == 0x80u) {
      --start;
      ++cont;
    }
    const unsigned char lead = static_cast<unsigned char>(v[start]);
    size_t expected = 1;
    if ((lead & 0xE0u) == 0xC0u) {
      expected = 2;
    } else if ((lead & 0xF0u) == 0xE0u) {
      expected = 3;
    } else if ((lead & 0xF8u) == 0xF0u) {
      expected = 4;
    }
    const size_t span_len = end - start;
    // Accept the multi-byte span if it matches the leader's expected length,
    // or if it is a truncated sequence at the very end of `v`.
    const bool valid_span =
        (expected > 1) &&
        (span_len == expected || (end == v.size() && span_len < expected));
    if (!valid_span) {
      start = end - 1;
    }
    out.append(v, start, end - start);
    end = start;
  }
  return out;
}

/// Appends a Unicode codepoint as UTF-8 bytes, returning false if invalid.
[[nodiscard]] inline bool append_utf8_codepoint(uint32_t cp, std::string &out) {
  return try_append_utf8_codepoint(out, cp);
}

/// Decodes `%XX` percent-encoded sequences (and optionally `+` -> space).
[[nodiscard]] inline std::string percent_decode(std::string_view input,
                                                  bool plus_as_space = false) {
  std::string out;
  out.reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    const char c = input[i];
    if (plus_as_space && c == '+') {
      out.push_back(' ');
    } else if (c == '%' && i + 2 < input.size()) {
      const int hi = hex_nibble(input[i + 1]);
      const int lo = hex_nibble(input[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
      out.push_back(c);
    } else {
      out.push_back(c);
    }
  }
  return out;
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
          if (preserve_newlines && i < src.size() && src[i] == '\n') {
            out.push_back('\n');
          }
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
