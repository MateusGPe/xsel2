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

} // namespace scraper
