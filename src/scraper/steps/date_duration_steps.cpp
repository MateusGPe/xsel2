#include "scraper/steps/type_steps.hpp"
#ifdef XSEL_USE_PHONE
#include "absl/container/flat_hash_set.h"
#include "scraper/steps/phone_backend.hpp"
#endif
#include "common/json_utils.hpp"
#include "common/number_parse.hpp"
#include "digger/scalar_parser.hpp"
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/time/clock.h>
#include <absl/time/time.h>
#include <array>
#include <charconv>
#include <cmath>
#include <cctype>
#include <iomanip>
#include <sstream>
#include <stdexcept>

#include "scraper/steps/type_steps_internal.hpp"

namespace scraper {

using type_detail::is_digit_char;
using type_detail::write_typed_values_to_dict;

namespace {

bool parse_with_auto_formats(std::string_view text, absl::TimeZone tz,
                            std::string_view explicit_fmt, absl::Time *out) {
  std::string err;
  if (!explicit_fmt.empty()) {
    return absl::ParseTime(explicit_fmt, text, tz, out, &err);
  }
  static constexpr std::array<std::string_view, 15> kFormats = {
      "%Y-%m-%dT%H:%M:%E*S%Ez",
      "%Y-%m-%dT%H:%M:%E*SZ",
      "%Y-%m-%dT%H:%M:%S",
      "%Y-%m-%d %H:%M:%S%Ez",
      "%Y-%m-%d %H:%M:%S",
      "%a, %d %b %Y %H:%M:%S %Z",
      "%a, %d %b %Y %H:%M:%S %z",
      "%Y-%m-%d",
      "%Y/%m/%d",
      "%d/%m/%Y",
      "%m/%d/%Y",
      "%d-%m-%Y",
      "%b %d, %Y",
      "%B %d, %Y",
      "%d %b %Y",
  };
  for (std::string_view fmt : kFormats) {
    if (absl::ParseTime(fmt, text, tz, out, &err)) {
      return true;
    }
  }
  return false;
}

std::optional<double> parse_unit_multiplier_seconds(std::string_view unit) {
  if (unit == "s" || unit == "sec" || unit == "secs" || unit == "second" ||
      unit == "seconds") {
    return 1.0;
  }
  if (unit == "m" || unit == "min" || unit == "mins" || unit == "minute" ||
      unit == "minutes") {
    return 60.0;
  }
  if (unit == "h" || unit == "hr" || unit == "hrs" || unit == "hour" ||
      unit == "hours") {
    return 3600.0;
  }
  if (unit == "d" || unit == "day" || unit == "days") {
    return 86400.0;
  }
  if (unit == "w" || unit == "wk" || unit == "wks" || unit == "week" ||
      unit == "weeks") {
    return 7.0 * 86400.0;
  }
  if (unit == "mo" || unit == "mos" || unit == "month" || unit == "months") {
    return 30.0 * 86400.0;
  }
  if (unit == "y" || unit == "yr" || unit == "yrs" || unit == "year" ||
      unit == "years") {
    return 365.0 * 86400.0;
  }
  return std::nullopt;
}

bool parse_relative_date(std::string_view text, absl::Time base_time,
                         absl::Time *out) {
  const std::string lower =
      absl::AsciiStrToLower(absl::StripAsciiWhitespace(text));
  if (lower == "just now" || lower == "now" || lower == "today") {
    *out = base_time;
    return true;
  }
  if (lower == "yesterday") {
    *out = base_time - absl::Hours(24);
    return true;
  }
  if (lower == "tomorrow") {
    *out = base_time + absl::Hours(24);
    return true;
  }

  std::vector<std::string_view> tokens;
  size_t i = 0;
  while (i < lower.size()) {
    while (i < lower.size() &&
           std::isspace(static_cast<unsigned char>(lower[i]))) {
      ++i;
    }
    if (i >= lower.size()) {
      break;
    }
    const size_t start = i;
    while (i < lower.size() &&
           !std::isspace(static_cast<unsigned char>(lower[i]))) {
      ++i;
    }
    tokens.push_back(std::string_view(lower).substr(start, i - start));
  }

  if (tokens.size() == 2 && (tokens[0] == "last" || tokens[0] == "next")) {
    if (auto mult = parse_unit_multiplier_seconds(tokens[1])) {
      const double sign = (tokens[0] == "last") ? -1.0 : 1.0;
      *out = base_time + absl::Seconds(sign * (*mult));
      return true;
    }
  }

  double sign = 0.0;
  size_t num_idx = 0;
  size_t unit_idx = 0;
  if (tokens.size() == 3 && tokens[2] == "ago") {
    sign = -1.0;
    num_idx = 0;
    unit_idx = 1;
  } else if (tokens.size() == 3 && tokens[0] == "in") {
    sign = 1.0;
    num_idx = 1;
    unit_idx = 2;
  } else {
    return false;
  }

  double qty = 0.0;
  if (tokens[num_idx] == "a" || tokens[num_idx] == "an") {
    qty = 1.0;
  } else if (!xsel::common::parse_double(tokens[num_idx], qty)) {
    return false;
  }

  if (auto mult = parse_unit_multiplier_seconds(tokens[unit_idx])) {
    *out = base_time + absl::Seconds(sign * qty * (*mult));
    return true;
  }
  return false;
}

std::optional<double> parse_duration_seconds(std::string_view raw) {
  const std::string lower =
      absl::AsciiStrToLower(absl::StripAsciiWhitespace(raw));
  if (lower.empty()) {
    return std::nullopt;
  }

  // 1. ISO-8601 duration: P[n]DT[n]H[n]M[n]S or PT...
  if (lower[0] == 'p') {
    size_t i = 1;
    bool in_time = false;
    bool matched_any = false;
    double total = 0.0;
    while (i < lower.size()) {
      if (lower[i] == 't') {
        in_time = true;
        ++i;
        continue;
      }
      const size_t num_start = i;
      while (i < lower.size() &&
             (is_digit_char(lower[i]) || lower[i] == '.')) {
        ++i;
      }
      if (i == num_start || i >= lower.size()) {
        return std::nullopt;
      }
      double num = 0.0;
      if (!xsel::common::parse_double(
              std::string_view(lower).substr(num_start, i - num_start), num)) {
        return std::nullopt;
      }
      const char designator = lower[i++];
      matched_any = true;
      if (designator == 'd' && !in_time) {
        total += num * 86400.0;
      } else if (designator == 'h' && in_time) {
        total += num * 3600.0;
      } else if (designator == 'm') {
        total += num * (in_time ? 60.0 : 30.0 * 86400.0);
      } else if (designator == 's' && in_time) {
        total += num;
      } else {
        return std::nullopt;
      }
    }
    return matched_any ? std::optional<double>(total) : std::nullopt;
  }

  // 2. Colon format: MM:SS or HH:MM:SS (with optional fractional seconds)
  if (lower.find(':') != std::string::npos) {
    std::vector<double> parts;
    size_t pos = 0;
    while (pos <= lower.size()) {
      const size_t colon = lower.find(':', pos);
      const std::string_view part =
          (colon == std::string::npos)
              ? std::string_view(lower).substr(pos)
              : std::string_view(lower).substr(pos, colon - pos);
      if (part.empty()) {
        return std::nullopt;
      }
      double v = 0.0;
      if (!xsel::common::parse_double(part, v) || v < 0.0) {
        return std::nullopt;
      }
      parts.push_back(v);
      if (colon == std::string::npos) {
        break;
      }
      pos = colon + 1;
    }
    if (parts.size() == 2) {
      return parts[0] * 60.0 + parts[1];
    }
    if (parts.size() == 3) {
      return parts[0] * 3600.0 + parts[1] * 60.0 + parts[2];
    }
    return std::nullopt;
  }

  // 3. Prose duration: e.g. "1h 5m 20s", "12 min 30 sec", "2 hours"
  size_t i = 0;
  double total = 0.0;
  bool matched_any = false;
  while (i < lower.size()) {
    while (i < lower.size() &&
           (std::isspace(static_cast<unsigned char>(lower[i])) ||
            lower[i] == ',')) {
      ++i;
    }
    if (i >= lower.size()) {
      break;
    }
    if (std::string_view(lower).substr(i).starts_with("and") &&
        (i + 3 == lower.size() ||
         std::isspace(static_cast<unsigned char>(lower[i + 3])))) {
      i += 3;
      continue;
    }
    const size_t num_start = i;
    while (i < lower.size() && (is_digit_char(lower[i]) || lower[i] == '.')) {
      ++i;
    }
    if (i == num_start) {
      return std::nullopt;
    }
    double num = 0.0;
    if (!xsel::common::parse_double(
            std::string_view(lower).substr(num_start, i - num_start), num)) {
      return std::nullopt;
    }
    while (i < lower.size() &&
           std::isspace(static_cast<unsigned char>(lower[i]))) {
      ++i;
    }
    const size_t unit_start = i;
    while (i < lower.size() &&
           std::isalpha(static_cast<unsigned char>(lower[i]))) {
      ++i;
    }
    const std::string_view unit =
        std::string_view(lower).substr(unit_start, i - unit_start);
    auto mult = parse_unit_multiplier_seconds(unit);
    if (!mult.has_value() || *mult > 86400.0) {
      return std::nullopt;
    }
    total += num * (*mult);
    matched_any = true;
  }
  return matched_any ? std::optional<double>(total) : std::nullopt;
}

} // namespace

ParseDurationStep::ParseDurationStep(std::string_view key,
                                     std::string_view unit, InsertOptions opts)
    : key_(key), opts_(opts) {
  static constexpr std::array<std::pair<std::string_view, Unit>, 9> kUnits = {{
      {"seconds", Unit::Seconds},
      {"sec", Unit::Seconds},
      {"s", Unit::Seconds},
      {"ms", Unit::Milliseconds},
      {"millisecond", Unit::Milliseconds},
      {"milliseconds", Unit::Milliseconds},
      {"minutes", Unit::Minutes},
      {"min", Unit::Minutes},
      {"m", Unit::Minutes},
  }};
  for (const auto &[name, val] : kUnits) {
    if (absl::EqualsIgnoreCase(unit, name)) {
      unit_ = val;
      return;
    }
  }
  throw std::invalid_argument(
      "parse_duration: unknown unit '" + std::string(unit) +
      "' (expected 'seconds', 'ms', or 'minutes')");
}

void ParseDurationStep::apply(Node, std::vector<std::string> &values,
                              jsoncons::json &dict) {
  std::vector<std::string> out_str;
  std::vector<jsoncons::json> out_json;
  out_str.reserve(values.size());
  out_json.reserve(values.size());

  for (const auto &v : values) {
    auto sec = parse_duration_seconds(v);
    if (!sec.has_value()) {
      continue;
    }
    double scaled = *sec;
    if (unit_ == Unit::Milliseconds) {
      scaled *= 1000.0;
    } else if (unit_ == Unit::Minutes) {
      scaled /= 60.0;
    }
    double intpart = 0.0;
    if (std::isfinite(scaled) && std::modf(scaled, &intpart) == 0.0 &&
        scaled >= -9007199254740992.0 && scaled <= 9007199254740992.0) {
      const int64_t iv = static_cast<int64_t>(intpart);
      out_str.push_back(std::to_string(iv));
      out_json.emplace_back(iv);
    } else {
      std::ostringstream oss;
      oss << std::setprecision(12) << scaled;
      out_str.push_back(oss.str());
      out_json.emplace_back(scaled);
    }
  }

  if (!key_.empty()) {
    write_typed_values_to_dict(dict, key_, std::move(out_json), opts_);
    values.clear();
  } else {
    values = std::move(out_str);
  }
}

void ParseDateStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &dict) {
  absl::TimeZone tz = absl::UTCTimeZone();
  if (!tz_.empty() && tz_ != "UTC") {
    if (!absl::LoadTimeZone(tz_, &tz)) {
      throw std::invalid_argument("parse_date: unknown timezone '" + tz_ + "'");
    }
  }

  absl::Time base_time = absl::Now();
  if (!now_.empty()) {
    if (!parse_with_auto_formats(now_, tz, "", &base_time)) {
      throw std::invalid_argument("parse_date: invalid 'now' timestamp '" +
                                  now_ + "'");
    }
  }

  std::vector<std::string> out_values;
  std::vector<jsoncons::json> out_json;
  out_values.reserve(values.size());
  out_json.reserve(values.size());

  for (const auto &raw : values) {
    std::string_view trimmed = absl::StripAsciiWhitespace(raw);
    if (trimmed.empty()) {
      continue;
    }
    absl::Time parsed;
    if (!parse_with_auto_formats(trimmed, tz, fmt_, &parsed)) {
      if (!fmt_.empty() || !parse_relative_date(trimmed, base_time, &parsed)) {
        continue;
      }
    }
    if (output_ == "unix") {
      const int64_t sec = absl::ToUnixSeconds(parsed);
      out_values.push_back(std::to_string(sec));
      out_json.emplace_back(sec);
    } else if (output_ == "unix_ms") {
      const int64_t ms = absl::ToUnixMillis(parsed);
      out_values.push_back(std::to_string(ms));
      out_json.emplace_back(ms);
    } else if (output_ == "date") {
      std::string formatted = absl::FormatTime("%Y-%m-%d", parsed, tz);
      out_values.push_back(formatted);
      out_json.emplace_back(std::move(formatted));
    } else if (output_.empty() || output_ == "iso") {
      const std::string_view iso_fmt =
          (tz_ == "UTC" || tz_.empty()) ? "%Y-%m-%dT%H:%M:%SZ"
                                        : "%Y-%m-%dT%H:%M:%S%Ez";
      std::string formatted = absl::FormatTime(iso_fmt, parsed, tz);
      out_values.push_back(formatted);
      out_json.emplace_back(std::move(formatted));
    } else {
      std::string formatted = absl::FormatTime(output_, parsed, tz);
      out_values.push_back(formatted);
      out_json.emplace_back(std::move(formatted));
    }
  }

  if (!key_.empty()) {
    if (!out_json.empty()) {
      if (out_json.size() == 1) {
        insert_into_json(dict, key_, std::move(out_json.front()), opts_);
      } else {
        jsoncons::json arr = jsoncons::json::array();
        for (auto &item : out_json) {
          arr.push_back(std::move(item));
        }
        insert_into_json(dict, key_, std::move(arr), opts_);
      }
    }
    values.clear();
  } else {
    values = std::move(out_values);
  }
}


void FormatDateStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  const std::string_view out_fmt =
      fmt_.empty() ? std::string_view("%Y-%m-%dT%H:%M:%SZ")
                   : std::string_view(fmt_);

  std::vector<std::string> out_values;
  std::vector<jsoncons::json> out_json;
  for (const auto &raw : values) {
    std::string_view trimmed = absl::StripAsciiWhitespace(raw);
    if (trimmed.empty()) {
      continue;
    }
    absl::Time parsed;
    if (!parse_with_auto_formats(trimmed, tz_val_, input_fmt_, &parsed)) {
      int64_t epoch = 0;
      const auto fc = std::from_chars(trimmed.data(),
                                      trimmed.data() + trimmed.size(), epoch);
      if (input_fmt_.empty() && fc.ec == std::errc{} &&
          fc.ptr == trimmed.data() + trimmed.size()) {
        parsed = (std::abs(epoch) >= 100000000000LL)
                     ? absl::FromUnixMillis(epoch)
                     : absl::FromUnixSeconds(epoch);
      } else {
        continue;
      }
    }
    std::string formatted = absl::FormatTime(out_fmt, parsed, tz_val_);
    out_values.push_back(formatted);
    out_json.emplace_back(std::move(formatted));
  }

  if (!key_.empty()) {
    if (!out_json.empty()) {
      write_typed_values_to_dict(dict, key_, std::move(out_json), opts_);
    }
    values.clear();
  } else {
    values = std::move(out_values);
  }
}


} // namespace scraper
