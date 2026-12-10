#pragma once

#include "DomBackend.h"
#include "Exceptions.h"
#include "Platform.h"
#include <algorithm>
#include <string>
#include <string_view>

[[nodiscard]] constexpr char asciiToLower(char c) noexcept {
  auto uc = static_cast<unsigned char>(c);
  return (uc >= 'A' && uc <= 'Z') ? static_cast<char>(uc + ('a' - 'A')) : c;
}

[[nodiscard]] constexpr char asciiToUpper(char c) noexcept {
  auto uc = static_cast<unsigned char>(c);
  return (uc >= 'a' && uc <= 'z') ? static_cast<char>(uc - ('a' - 'A')) : c;
}

[[nodiscard]] constexpr bool isAsciiSpace(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
         c == '\v';
}

[[nodiscard]] inline std::string toLower(std::string_view s) {
  std::string result(s);
  std::transform(result.begin(), result.end(), result.begin(),
                 [](char c) -> char { return asciiToLower(c); });
  return result;
}

[[nodiscard]] inline std::string toUpper(std::string_view s) {
  std::string result(s);
  std::transform(result.begin(), result.end(), result.begin(),
                 [](char c) -> char { return asciiToUpper(c); });
  return result;
}

[[nodiscard]] inline std::string normalizeHtmlText(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  bool in_ws = true;
  for (unsigned char c : text) {
    if (isAsciiSpace(static_cast<char>(c))) {
      if (!in_ws) {
        out.push_back(' ');
        in_ws = true;
      }
    } else {
      out.push_back(static_cast<char>(c));
      in_ws = false;
    }
  }
  if (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}
