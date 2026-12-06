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

namespace scraper {

namespace {

bool is_digit_char(char c) noexcept {
  return c >= '0' && c <= '9';
}

std::optional<bool> parse_bool_literal(std::string_view s) {
  const std::string lower =
      absl::AsciiStrToLower(absl::StripAsciiWhitespace(s));
  if (lower == "true" || lower == "1" || lower == "yes" || lower == "y" ||
      lower == "on" || lower == "in stock" || lower == "available") {
    return true;
  }
  if (lower == "false" || lower == "0" || lower == "no" || lower == "n" ||
      lower == "off" || lower == "out of stock" || lower == "unavailable") {
    return false;
  }
  return std::nullopt;
}

std::optional<int64_t> parse_int_literal(std::string_view s) {
  const std::string_view trimmed = absl::StripAsciiWhitespace(s);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  int64_t val = 0;
  const auto [ptr, ec] =
      std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), val);
  if (ec == std::errc{} && ptr == trimmed.data() + trimmed.size()) {
    return val;
  }
  return std::nullopt;
}

std::optional<double> parse_float_literal(std::string_view s) {
  const std::string_view trimmed = absl::StripAsciiWhitespace(s);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  double val = 0.0;
  if (xsel::common::parse_double(trimmed, val)) {
    return val;
  }
  return std::nullopt;
}

void write_typed_values_to_dict(jsoncons::json &dict, std::string_view key,
                                std::vector<jsoncons::json> &&items,
                                const InsertOptions &opts) {
  if (items.size() == 1) {
    insert_into_json(dict, key, std::move(items[0]), opts);
  } else if (items.size() > 1) {
    jsoncons::json arr = jsoncons::json::array();
    for (auto &item : items) {
      arr.push_back(std::move(item));
    }
    insert_into_json(dict, key, std::move(arr), opts);
  }
}

} // namespace

ValueType parse_value_type_name(std::string_view type_name) {
  static constexpr std::array<std::pair<std::string_view, ValueType>, 10>
      kTypes = {{
          {"string", ValueType::String},
          {"str", ValueType::String},
          {"int", ValueType::Int},
          {"integer", ValueType::Int},
          {"float", ValueType::Float},
          {"double", ValueType::Float},
          {"number", ValueType::Number},
          {"num", ValueType::Number},
          {"bool", ValueType::Bool},
          {"boolean", ValueType::Bool},
      }};
  for (const auto &[name, val] : kTypes) {
    if (absl::EqualsIgnoreCase(type_name, name)) {
      return val;
    }
  }
  if (absl::EqualsIgnoreCase(type_name, "auto")) {
    return ValueType::Auto;
  }
  throw std::runtime_error("Unknown ValueType: " + std::string(type_name));
}

std::optional<std::string> extract_number_string(std::string_view input,
                                                 std::string_view decimal,
                                                 std::string_view thousands,
                                                 bool allow_float,
                                                 bool compact, bool si,
                                                 bool si_loose) {
  const std::string_view trimmed = absl::StripAsciiWhitespace(input);
  if (trimmed.empty()) {
    return std::nullopt;
  }

  // Locate start of numeric token (first digit, or '-'/'+'/'(' preceding a digit).
  size_t i = 0;
  bool negative = false;
  bool accounting_parens = false;

  while (i < trimmed.size()) {
    if (is_digit_char(trimmed[i])) {
      break;
    }
    if (allow_float && !decimal.empty() &&
        trimmed.substr(i).starts_with(decimal) &&
        i + decimal.size() < trimmed.size() &&
        is_digit_char(trimmed[i + decimal.size()])) {
      break;
    }
    if (trimmed[i] == '-' && i + 1 < trimmed.size() &&
        (is_digit_char(trimmed[i + 1]) ||
         (allow_float && !decimal.empty() &&
          trimmed.substr(i + 1).starts_with(decimal)))) {
      negative = true;
      ++i;
      break;
    }
    if (trimmed[i] == '(' && i + 1 < trimmed.size() &&
        (is_digit_char(trimmed[i + 1]) || trimmed[i + 1] == '$' ||
         trimmed[i + 1] == ' ' ||
         (allow_float && !decimal.empty() &&
          trimmed.substr(i + 1).starts_with(decimal)))) {
      accounting_parens = true;
    } else if (trimmed[i] == ')') {
      accounting_parens = false;
    }
    ++i;
  }

  if (i >= trimmed.size()) {
    return std::nullopt;
  }

  std::string digits_out;
  bool seen_digit = false;
  bool seen_decimal = false;
  while (i < trimmed.size()) {
    if (is_digit_char(trimmed[i])) {
      digits_out.push_back(trimmed[i]);
      seen_digit = true;
      ++i;
    } else if (!thousands.empty() && trimmed.substr(i).starts_with(thousands)) {
      i += thousands.size();
    } else if (allow_float && !seen_decimal && !decimal.empty() &&
               trimmed.substr(i).starts_with(decimal)) {
      if (!seen_digit) {
        digits_out.push_back('0');
      }
      digits_out.push_back('.');
      seen_decimal = true;
      i += decimal.size();
    } else {
      break;
    }
  }

  if (!seen_digit) {
    return std::nullopt;
  }
  if (digits_out.back() == '.') {
    digits_out.pop_back();
  }

  bool has_exponent = false;
  if (allow_float && i < trimmed.size() &&
      (trimmed[i] == 'e' || trimmed[i] == 'E')) {
    size_t exp_pos = i + 1;
    if (exp_pos < trimmed.size() &&
        (trimmed[exp_pos] == '+' || trimmed[exp_pos] == '-')) {
      ++exp_pos;
    }
    if (exp_pos < trimmed.size() && is_digit_char(trimmed[exp_pos])) {
      has_exponent = true;
      digits_out.push_back('e');
      if (trimmed[i + 1] == '+' || trimmed[i + 1] == '-') {
        digits_out.push_back(trimmed[i + 1]);
      }
      while (exp_pos < trimmed.size() && is_digit_char(trimmed[exp_pos])) {
        digits_out.push_back(trimmed[exp_pos]);
        ++exp_pos;
      }
      i = exp_pos;
    }
  }

  if (has_exponent) {
    double exp_val = 0.0;
    if (!xsel::common::parse_double(digits_out, exp_val) ||
        !std::isfinite(exp_val)) {
      return std::nullopt;
    }
  }

  double compact_mult = 1.0;
  size_t paren_search_start = i;
  if (si_loose || si || compact) {
    size_t j = i;
    while (j < trimmed.size() && trimmed[j] == ' ') {
      ++j;
    }
    if (j < trimmed.size()) {
      struct PrefixEntry {
        std::string_view sym;
        double mult;
      };
      // Returns: {matched_symbol, {mult, after_pos}}. If matched_symbol is true
      // and opt is nullopt, a symbol matched but was rejected by next_is_alpha.
      auto try_table = [&](const auto &table)
          -> std::pair<bool, std::optional<std::pair<double, size_t>>> {
        const std::string_view tail = trimmed.substr(j);
        for (const auto &entry : table) {
          if (tail.starts_with(entry.sym)) {
            const size_t after = j + entry.sym.size();
            const bool next_is_alpha =
                (after < trimmed.size()) &&
                std::isalpha(static_cast<unsigned char>(trimmed[after]));
            if (!next_is_alpha) {
              return {true, std::pair{entry.mult, after}};
            }
            return {true, std::nullopt};
          }
        }
        return {false, std::nullopt};
      };

      if (si_loose || si) {
        static constexpr PrefixEntry kSiLooseOverrides[] = {
            {"K", 1e3}, {"m", 1e6}, {"g", 1e9},
            {"t", 1e12}, {"B", 1e9}, {"b", 1e9},
        };
        static constexpr PrefixEntry kSiPrefixes[] = {
            {"da", 1e1},       {"\xC2\xB5", 1e-6}, {"\xCE\xBC", 1e-6},
            {"Q", 1e30},       {"R", 1e27},        {"Y", 1e24},
            {"Z", 1e21},       {"E", 1e18},        {"P", 1e15},
            {"T", 1e12},       {"G", 1e9},         {"M", 1e6},
            {"k", 1e3},        {"h", 1e2},         {"d", 1e-1},
            {"c", 1e-2},       {"m", 1e-3},        {"u", 1e-6},
            {"n", 1e-9},       {"p", 1e-12},       {"f", 1e-15},
            {"a", 1e-18},      {"z", 1e-21},       {"y", 1e-24},
            {"r", 1e-27},      {"q", 1e-30},
        };
        bool handled = false;
        std::optional<std::pair<double, size_t>> match;
        if (si_loose) {
          std::tie(handled, match) = try_table(kSiLooseOverrides);
        }
        if (!handled) {
          std::tie(handled, match) = try_table(kSiPrefixes);
        }
        if (match) {
          compact_mult = match->first;
          paren_search_start = match->second;
        }
      } else {
        static constexpr PrefixEntry kCompactPrefixes[] = {
            {"k", 1e3}, {"K", 1e3}, {"m", 1e6}, {"M", 1e6},
            {"b", 1e9}, {"B", 1e9}, {"t", 1e12}, {"T", 1e12},
        };
        if (auto [handled, match] = try_table(kCompactPrefixes); match) {
          compact_mult = match->first;
          paren_search_start = match->second;
        }
      }
    }
  }

  const bool is_neg =
      negative ||
      (accounting_parens &&
       trimmed.find(')', paren_search_start) != std::string_view::npos);

  if (compact_mult != 1.0) {
    double val = 0.0;
    if (xsel::common::parse_double(digits_out, val)) {
      val *= compact_mult;
      if (!std::isfinite(val)) {
        return std::nullopt;
      }
      if (is_neg) {
        val = -val;
      }
      double intpart = 0.0;
      if (std::isfinite(val) && std::modf(val, &intpart) == 0.0 &&
          val >= -9007199254740992.0 && val <= 9007199254740992.0) {
        return std::to_string(static_cast<int64_t>(intpart));
      }
      std::ostringstream oss;
      oss << std::setprecision(15) << val;
      return oss.str();
    }
  }

  if (is_neg) {
    return "-" + digits_out;
  }
  return digits_out;
}

jsoncons::json coerce_string_to_json(std::string_view s, ValueType type) {
  const std::string_view trimmed = absl::StripAsciiWhitespace(s);
  switch (type) {
  case ValueType::String:
    return jsoncons::json(std::string(s));
  case ValueType::Int: {
    if (auto iv = parse_int_literal(trimmed)) {
      return jsoncons::json(*iv);
    }
    if (auto dv = parse_float_literal(trimmed)) {
      constexpr double kMinInt64 = -9223372036854775808.0;
      constexpr double kMaxInt64Plus1 = 9223372036854775808.0;
      if (*dv >= kMinInt64 && *dv < kMaxInt64Plus1) {
        return jsoncons::json(static_cast<int64_t>(*dv));
      }
    }
    return jsoncons::json::null();
  }
  case ValueType::Float: {
    if (auto dv = parse_float_literal(trimmed)) {
      return jsoncons::json(*dv);
    }
    return jsoncons::json::null();
  }
  case ValueType::Number: {
    jsoncons::json parsed = digger::detail::parse_number_literal(trimmed);
    if (parsed.is_number()) {
      return parsed;
    }
    return jsoncons::json::null();
  }
  case ValueType::Bool: {
    if (auto bv = parse_bool_literal(trimmed)) {
      return jsoncons::json(*bv);
    }
    return jsoncons::json::null();
  }
  case ValueType::Auto: {
    if (trimmed.empty()) {
      return jsoncons::json(std::string(s));
    }
    const std::string lower = absl::AsciiStrToLower(trimmed);
    if (lower == "true") {
      return jsoncons::json(true);
    }
    if (lower == "false") {
      return jsoncons::json(false);
    }
    if (lower == "null") {
      return jsoncons::json::null();
    }
    return digger::detail::parse_number_literal(trimmed);
  }
  }
  return jsoncons::json(std::string(s));
}

void ParseNumberStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  std::vector<std::string> normalized;
  normalized.reserve(values.size());
  for (const auto &v : values) {
    if (auto num = extract_number_string(v, decimal_, thousands_, allow_float_,
                                         compact_, si_, si_loose_)) {
      normalized.push_back(std::move(*num));
    }
  }

  if (!key_.empty()) {
    std::vector<jsoncons::json> typed;
    typed.reserve(normalized.size());
    for (const auto &n : normalized) {
      typed.push_back(coerce_string_to_json(
          n, allow_float_ ? ValueType::Number : ValueType::Int));
    }
    write_typed_values_to_dict(dict, key_, std::move(typed), opts_);
    values.clear();
  } else {
    values = std::move(normalized);
  }
}

void CastValuesStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  std::vector<jsoncons::json> typed;
  std::vector<std::string> normalized;
  typed.reserve(values.size());
  normalized.reserve(values.size());

  for (const auto &v : values) {
    jsoncons::json coerced = coerce_string_to_json(v, target_type_);
    if (coerced.is_null() && default_val_.has_value()) {
      coerced = *default_val_;
    }
    if (!coerced.is_null() || default_val_.has_value()) {
      normalized.push_back(xsel::common::json_to_string(coerced));
      typed.push_back(std::move(coerced));
    }
  }

  if (!key_.empty()) {
    write_typed_values_to_dict(dict, key_, std::move(typed), opts_);
    values.clear();
  } else {
    values = std::move(normalized);
  }
}

jsoncons::json CastKeysStep::transform(const jsoncons::json &input) const {
  return cast_impl(input, 0);
}

jsoncons::json CastKeysStep::cast_impl(const jsoncons::json &input,
                                       int depth) const {
  xsel::common::check_json_depth(depth, "CastKeysStep");
  if (input.is_array()) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &elem : input.array_range()) {
      arr.push_back(cast_impl(elem, depth + 1));
    }
    return arr;
  }
  if (!input.is_object()) {
    return input;
  }

  jsoncons::json out = input;
  for (const auto &[key, target_type] : schema_) {
    if (!out.contains(key)) {
      continue;
    }
    const auto &val = out[key];
    if (val.is_string()) {
      out.insert_or_assign(key,
                           coerce_string_to_json(val.as_string_view(), target_type));
    } else if (val.is_array()) {
      jsoncons::json arr = jsoncons::json::array();
      for (const auto &elem : val.array_range()) {
        if (elem.is_string()) {
          arr.push_back(coerce_string_to_json(elem.as_string_view(), target_type));
        } else {
          arr.push_back(elem);
        }
      }
      out.insert_or_assign(key, std::move(arr));
    }
  }
  return out;
}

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

namespace {

bool is_iso4217_code(std::string_view code) {
  static const absl::flat_hash_set<std::string_view> kCodes = {
      "AED", "AFN", "ALL", "AMD", "ANG", "AOA", "ARS", "AUD", "AWG", "AZN",
      "BAM", "BBD", "BDT", "BGN", "BHD", "BIF", "BMD", "BND", "BOB", "BOV",
      "BRL", "BSD", "BTN", "BWP", "BYN", "BZD", "CAD", "CDF", "CHE", "CHF",
      "CHW", "CLF", "CLP", "CNY", "COP", "COU", "CRC", "CUC", "CUP", "CVE",
      "CZK", "DJF", "DKK", "DOP", "DZD", "EGP", "ERN", "ETB", "EUR", "FJD",
      "FKP", "GBP", "GEL", "GHS", "GIP", "GMD", "GNF", "GTQ", "GYD", "HKD",
      "HNL", "HRK", "HTG", "HUF", "IDR", "ILS", "INR", "IQD", "IRR", "ISK",
      "JMD", "JOD", "JPY", "KES", "KGS", "KHR", "KMF", "KPW", "KRW", "KWD",
      "KYD", "KZT", "LAK", "LBP", "LKR", "LRD", "LSL", "LYD", "MAD", "MDL",
      "MGA", "MKD", "MMK", "MNT", "MOP", "MRU", "MUR", "MVR", "MWK", "MXN",
      "MXV", "MYR", "MZN", "NAD", "NGN", "NIO", "NOK", "NPR", "NZD", "OMR",
      "PAB", "PEN", "PGK", "PHP", "PKR", "PLN", "PYG", "QAR", "RON", "RSD",
      "RUB", "RWF", "SAR", "SBD", "SCR", "SDG", "SEK", "SGD", "SHP", "SLE",
      "SLL", "SOS", "SRD", "SSP", "STN", "SVC", "SYP", "SZL", "THB", "TJS",
      "TMT", "TND", "TOP", "TRY", "TTD", "TWD", "TZS", "UAH", "UGX", "USD",
      "USN", "UYI", "UYU", "UYW", "UZS", "VED", "VES", "VND", "VUV", "WST",
      "XAF", "XAG", "XAU", "XBA", "XBB", "XBC", "XBD", "XCD", "XDR", "XOF",
      "XPD", "XPF", "XPT", "XSU", "XTS", "XUA", "XXX", "YER", "ZAR", "ZMW",
      "ZWL", "BTC", "ETH", "USDT", "USDC"};
  return kCodes.contains(code);
}

std::string detect_currency_in_text(std::string_view raw,
                                    std::string_view default_currency) {
  // 1. Check multi-character prefixed symbols first (longest match).
  struct SymPair {
    std::string_view sym;
    std::string_view iso;
  };
  static constexpr SymPair kSymbols[] = {
      {"Mex$", "MXN"}, {"MOP$", "MOP"}, {"US$", "USD"}, {"U$S", "USD"},
      {"U$D", "USD"},  {"CA$", "CAD"},  {"AU$", "AUD"}, {"NZ$", "NZD"},
      {"HK$", "HKD"},  {"SG$", "SGD"},  {"NT$", "TWD"}, {"RD$", "DOP"},
      {"AR$", "ARS"},  {"CL$", "CLP"},  {"CO$", "COP"}, {"TT$", "TTD"},
      {"BZ$", "BZD"},  {"GY$", "GYD"},  {"SR$", "SRD"}, {"FJ$", "FJD"},
      {"EC$", "XCD"},  {"KY$", "KYD"},  {"GH₵", "GHS"}, {"FCFA", "XAF"},
      {"CFA", "XOF"},  {"R$", "BRL"},   {"C$", "CAD"},  {"A$", "AUD"},
      {"S$", "SGD"},   {"J$", "JMD"},   {"B$", "BSD"},  {"N$", "NAD"},
      {"Z$", "ZWL"},   {"S/", "PEN"},   {"zł", "PLN"},  {"Kč", "CZK"},
      {"Ft", "HUF"},   {"kr", "SEK"},   {"RM", "MYR"},  {"Rp", "IDR"},
      {"Rs", "INR"},   {"Bs", "VES"},   {"€", "EUR"},   {"£", "GBP"},
      {"￡", "GBP"},  {"¥", "JPY"},   {"￥", "JPY"},  {"₹", "INR"},
      {"₩", "KRW"},   {"₽", "RUB"},   {"₺", "TRY"},   {"₴", "UAH"},
      {"₪", "ILS"},   {"₫", "VND"},   {"฿", "THB"},   {"₱", "PHP"},
      {"₦", "NGN"},   {"₲", "PYG"},   {"₡", "CRC"},   {"₸", "KZT"},
      {"₼", "AZN"},   {"₾", "GEL"},   {"₿", "BTC"},   {"৳", "BDT"},
      {"៛", "KHR"},   {"₭", "LAK"},   {"₮", "MNT"},   {"₵", "GHS"},
      {"₢", "BRL"},   {"₣", "CHF"},   {"₤", "ITL"},   {"₧", "ESP"},
      {"₨", "INR"},   {"$", "USD"},   {"＄", "USD"},  {"¢", "USD"},
  };

  // 2. Check explicit 3-letter ISO 4217 codes bounded by non-alpha chars.
  for (size_t i = 0; i + 3 <= raw.size(); ++i) {
    if (std::isalpha(static_cast<unsigned char>(raw[i])) &&
        std::isalpha(static_cast<unsigned char>(raw[i + 1])) &&
        std::isalpha(static_cast<unsigned char>(raw[i + 2]))) {
      const bool left_ok =
          (i == 0) || !std::isalpha(static_cast<unsigned char>(raw[i - 1]));
      const bool right_ok =
          (i + 3 == raw.size()) ||
          !std::isalpha(static_cast<unsigned char>(raw[i + 3]));
      if (left_ok && right_ok) {
        std::string upper = absl::AsciiStrToUpper(raw.substr(i, 3));
        if (is_iso4217_code(upper)) {
          return upper;
        }
      }
    }
  }

  for (const auto &entry : kSymbols) {
    if (raw.find(entry.sym) != std::string_view::npos) {
      return std::string(entry.iso);
    }
  }
  return std::string(default_currency);
}

std::optional<double> parse_disambiguated_number(std::string_view span,
                                                 bool negative) {
  if (span.empty()) {
    return std::nullopt;
  }
  const size_t last_dot = span.rfind('.');
  const size_t last_comma = span.rfind(',');
  std::string normalized;
  normalized.reserve(span.size() + 1);
  if (negative) {
    normalized.push_back('-');
  }

  char decimal_char = '\0';
  if (last_dot != std::string::npos && last_comma != std::string::npos) {
    decimal_char = (last_dot > last_comma) ? '.' : ',';
  } else if (last_comma != std::string::npos) {
    const size_t after = span.size() - last_comma - 1;
    const size_t comma_count = static_cast<size_t>(
        std::count(span.begin(), span.end(), ','));
    decimal_char =
        (comma_count == 1 && (after != 3 || (span.size() <= 5 && span[0] == '0')))
            ? ','
            : '\0';
  } else if (last_dot != std::string::npos) {
    const size_t after = span.size() - last_dot - 1;
    const size_t dot_count = static_cast<size_t>(
        std::count(span.begin(), span.end(), '.'));
    decimal_char =
        (dot_count == 1 && (after != 3 || (span.size() <= 5 && span[0] == '0')))
            ? '.'
            : '\0';
  }

  for (size_t i = 0; i < span.size(); ++i) {
    const char c = span[i];
    if (std::isdigit(static_cast<unsigned char>(c))) {
      normalized.push_back(c);
    } else if (c == decimal_char &&
               ((c == '.' && i == last_dot) || (c == ',' && i == last_comma))) {
      normalized.push_back('.');
    }
  }

  double val = 0.0;
  if (!xsel::common::parse_double(normalized, val) || !std::isfinite(val)) {
    return std::nullopt;
  }
  return val;
}

std::optional<double> byte_unit_multiplier(std::string_view unit_lower,
                                           bool allow_short_binary) {
  struct UnitEntry {
    std::string_view name;
    double mult;
    bool short_only;
  };
  static constexpr double kKB = 1000.0;
  static constexpr double kKiB = 1024.0;
  static constexpr UnitEntry kUnits[] = {
      {"", 1.0, true},
      {"b", 1.0, false},
      {"byte", 1.0, true},
      {"bytes", 1.0, false},
      {"kb", kKB, false},
      {"k", kKiB, true},
      {"kib", kKiB, false},
      {"mb", kKB * kKB, false},
      {"m", kKiB * kKiB, true},
      {"mib", kKiB * kKiB, false},
      {"gb", kKB * kKB * kKB, false},
      {"g", kKiB * kKiB * kKiB, true},
      {"gib", kKiB * kKiB * kKiB, false},
      {"tb", kKB * kKB * kKB * kKB, false},
      {"t", kKiB * kKiB * kKiB * kKiB, true},
      {"tib", kKiB * kKiB * kKiB * kKiB, false},
      {"pb", kKB * kKB * kKB * kKB * kKB, false},
      {"p", kKiB * kKiB * kKiB * kKiB * kKiB, true},
      {"pib", kKiB * kKiB * kKiB * kKiB * kKiB, false},
  };
  for (const auto &entry : kUnits) {
    if (entry.name == unit_lower && (allow_short_binary || !entry.short_only)) {
      return entry.mult;
    }
  }
  return std::nullopt;
}

std::optional<double> parse_price_amount(std::string_view raw) {
  // Find contiguous numeric span (digits, ',', '.', ' ', ''', '-')
  size_t start = 0;
  while (start < raw.size()) {
    const unsigned char c = static_cast<unsigned char>(raw[start]);
    if (std::isdigit(c) ||
        (c == '-' && start + 1 < raw.size() &&
         std::isdigit(static_cast<unsigned char>(raw[start + 1])))) {
      break;
    }
    ++start;
  }
  if (start >= raw.size()) {
    return std::nullopt;
  }

  std::string span;
  bool negative = false;
  if (raw[start] == '-') {
    negative = true;
    ++start;
  }
  for (size_t i = start; i < raw.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(raw[i]);
    if (std::isdigit(c) || c == '.' || c == ',' || c == '\'' || c == ' ') {
      if (c != ' ' && c != '\'') {
        span.push_back(static_cast<char>(c));
      }
    } else {
      break;
    }
  }
  while (!span.empty() && (span.back() == '.' || span.back() == ',')) {
    span.pop_back();
  }
  return parse_disambiguated_number(span, negative);
}

} // namespace

FormatDateStep::FormatDateStep(std::string_view fmt, std::string_view tz,
                               std::string_view input_fmt,
                               std::string_view key, InsertOptions opts)
    : fmt_(fmt), tz_(tz), input_fmt_(input_fmt), key_(key), opts_(opts) {
  if (!tz_.empty() && tz_ != "UTC") {
    if (!absl::LoadTimeZone(tz_, &tz_val_)) {
      throw std::invalid_argument("format_date: unknown timezone '" + tz_ +
                                  "'");
    }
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

void ParsePriceStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  std::vector<std::string> out_str;
  std::vector<jsoncons::json> out_json;

  for (const auto &raw : values) {
    auto amount = parse_price_amount(raw);
    if (!amount.has_value()) {
      continue;
    }
    std::string currency = detect_currency_in_text(raw, default_currency_);
    jsoncons::json obj = jsoncons::json::object();
    obj.insert_or_assign("amount", *amount);
    obj.insert_or_assign("currency", currency);

    if (prefix_.empty() && key_.empty()) {
      std::string dumped;
      obj.dump(dumped);
      out_str.push_back(std::move(dumped));
    }
    out_json.push_back(std::move(obj));
  }

  if (!prefix_.empty()) {
    if (!out_json.empty()) {
      std::vector<jsoncons::json> amounts;
      std::vector<jsoncons::json> currencies;
      amounts.reserve(out_json.size());
      currencies.reserve(out_json.size());
      for (const auto &item : out_json) {
        amounts.push_back(item["amount"]);
        currencies.push_back(item["currency"]);
      }
      write_typed_values_to_dict(dict, prefix_ + "amount", std::move(amounts),
                                 opts_);
      write_typed_values_to_dict(dict, prefix_ + "currency",
                                 std::move(currencies), opts_);
    }
    values.clear();
  } else if (!key_.empty()) {
    if (!out_json.empty()) {
      write_typed_values_to_dict(dict, key_, std::move(out_json), opts_);
    }
    values.clear();
  } else {
    values = std::move(out_str);
  }
}

ParseBytesStep::ParseBytesStep(std::string_view unit, std::string_view key,
                               InsertOptions opts)
    : unit_(unit), key_(key), opts_(opts) {
  const std::string unit_lower = absl::AsciiStrToLower(unit_);
  auto mult = byte_unit_multiplier(unit_lower, /*allow_short_binary=*/false);
  if (!mult.has_value()) {
    throw std::invalid_argument("parse_bytes: unknown output unit '" + unit_ +
                                "'");
  }
  divisor_ = *mult;
}

void ParseBytesStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  std::vector<std::string> out_str;
  std::vector<jsoncons::json> out_json;
  for (const auto &raw : values) {
    std::string_view s = absl::StripAsciiWhitespace(raw);
    if (s.empty()) {
      continue;
    }
    size_t pos = 0;
    bool negative = false;
    if (s[pos] == '-' || s[pos] == '+') {
      negative = (s[pos] == '-');
      ++pos;
    }
    std::string span;
    size_t num_end = pos;
    while (num_end < s.size()) {
      const unsigned char c = static_cast<unsigned char>(s[num_end]);
      if (std::isdigit(c) || c == '.' || c == ',') {
        span.push_back(static_cast<char>(c));
        ++num_end;
      } else {
        break;
      }
    }
    while (!span.empty() && (span.back() == '.' || span.back() == ',')) {
      span.pop_back();
    }
    auto num = parse_disambiguated_number(span, negative);
    if (!num.has_value()) {
      continue;
    }
    std::string suffix =
        absl::AsciiStrToLower(absl::StripAsciiWhitespace(s.substr(num_end)));
    auto mult = byte_unit_multiplier(suffix, /*allow_short_binary=*/true);
    if (!mult.has_value()) {
      continue;
    }

    const double scaled = (*num * *mult) / divisor_;
    if (!std::isfinite(scaled)) {
      continue;
    }
    if (divisor_ == 1.0) {
      constexpr double kMinInt64 = -9223372036854775808.0;
      constexpr double kMaxInt64Plus1 = 9223372036854775808.0;
      if (scaled >= kMinInt64 && scaled < kMaxInt64Plus1) {
        const auto bytes_int = static_cast<int64_t>(std::llround(scaled));
        out_str.push_back(std::to_string(bytes_int));
        out_json.emplace_back(bytes_int);
      } else {
        out_str.push_back(xsel::common::json_to_string(jsoncons::json(scaled)));
        out_json.emplace_back(scaled);
      }
    } else {
      out_str.push_back(xsel::common::json_to_string(jsoncons::json(scaled)));
      out_json.emplace_back(scaled);
    }
  }

  if (!key_.empty()) {
    if (!out_json.empty()) {
      write_typed_values_to_dict(dict, key_, std::move(out_json), opts_);
    }
    values.clear();
  } else {
    values = std::move(out_str);
  }
}

#ifdef XSEL_USE_PHONE
void FormatPhoneStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  const auto parsed_style = xsel::phone::parse_style(style_);
  std::vector<std::string> out;
  out.reserve(values.size());
  for (auto &val : values) {
    if (auto formatted =
            xsel::phone::format_phone(val, default_country_, parsed_style)) {
      out.push_back(std::move(*formatted));
    } else if (!drop_invalid_) {
      out.push_back(std::move(val));
    }
  }
  values = std::move(out);
}

void ExtractPhonesStep::apply(Node, std::vector<std::string> &values,
                              jsoncons::json &) {
  const auto parsed_style = xsel::phone::parse_style(style_);
  std::vector<std::string> out;
  absl::flat_hash_set<std::string> seen;
  for (const auto &val : values) {
    for (auto &phone : xsel::phone::extract_phones(val, default_country_,
                                                   parsed_style, deduplicate_)) {
      if (!deduplicate_ || seen.insert(phone).second) {
        out.push_back(std::move(phone));
      }
    }
  }
  values = std::move(out);
}
#endif // XSEL_USE_PHONE

} // namespace scraper
