#pragma once

#include <charconv>
#include <cmath>
#include <cstring>
#include <sstream>
#include <string>
#include <string_view>

#if defined(__APPLE__)
#define XSEL_USE_STRTOD_DOUBLE_FALLBACK 1
#include <cerrno>
#include <cstdlib>
#include <xlocale.h>
#else
#define XSEL_USE_STRTOD_DOUBLE_FALLBACK 0
#endif

namespace xsel::common {

/// Parses a strict finite decimal/scientific `double` matching `std::from_chars`
/// semantics (no leading whitespace, no leading `+`, no hex floats, full match).
/// Uses `strtod_l` with the C locale on Apple platforms where
/// `std::from_chars(..., double)` is unavailable in Apple libc++.
[[nodiscard]] inline bool parse_double(std::string_view sv, double &out) noexcept {
  if (sv.empty()) {
    return false;
  }

#if !XSEL_USE_STRTOD_DOUBLE_FALLBACK
  double val = 0.0;
  const auto [ptr, ec] =
      std::from_chars(sv.data(), sv.data() + sv.size(), val);
  if (ec != std::errc{} || ptr != sv.data() + sv.size() || !std::isfinite(val)) {
    return false;
  }
  out = val;
  return true;
#else
  const unsigned char first = static_cast<unsigned char>(sv.front());
  if (first <= ' ' || first == '+') {
    return false;
  }
  // Reject hex floats (0x / 0X / -0x / -0X) which strtod_l accepts but
  // std::from_chars(chars_format::general) does not.
  const size_t prefix_pos = (sv.front() == '-') ? 1 : 0;
  if (sv.size() >= prefix_pos + 2 && sv[prefix_pos] == '0' &&
      (sv[prefix_pos + 1] == 'x' || sv[prefix_pos + 1] == 'X')) {
    return false;
  }

  char stack_buf[64];
  std::string heap_buf;
  const char *cstr = nullptr;
  if (sv.size() < sizeof(stack_buf)) {
    std::memcpy(stack_buf, sv.data(), sv.size());
    stack_buf[sv.size()] = '\0';
    cstr = stack_buf;
  } else {
    heap_buf.assign(sv);
    cstr = heap_buf.c_str();
  }

  errno = 0;
  char *end = nullptr;
  const double val = strtod_l(cstr, &end, nullptr);
  if (errno == ERANGE || end != cstr + sv.size() || !std::isfinite(val)) {
    return false;
  }
  out = val;
  return true;
#endif
}

/// Formats a `double` using `std::to_chars` when available, falling back to
/// `std::ostringstream` on Apple platforms where floating-point `std::to_chars`
/// is unavailable for deployment targets below macOS 13.3.
[[nodiscard]] inline std::string format_double_short(double val) {
#if !defined(__APPLE__)
  char buf[64];
  const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), val);
  if (ec == std::errc{}) {
    return std::string(buf, static_cast<size_t>(ptr - buf));
  }
#endif
  std::ostringstream oss;
  oss << val;
  return oss.str();
}

} // namespace xsel::common
