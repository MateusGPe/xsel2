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

namespace {

using type_detail::is_digit_char;
using type_detail::write_typed_values_to_dict;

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
