#include "scraper/steps/phone_backend.hpp"

#ifdef XSEL_USE_PHONE

#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include <algorithm>
#include <cctype>
#include <mutex>
#include <re2/re2.h>
#include <stdexcept>

#ifdef XSEL_USE_LIBPHONENUMBER
#include <phonenumbers/phonenumbermatch.h>
#include <phonenumbers/phonenumbermatcher.h>
#include <phonenumbers/phonenumberutil.h>
#else
#include "common/phone_metadata.hpp"
#endif

namespace xsel::phone {

Style parse_style(std::string_view style) {
  const std::string lower = absl::AsciiStrToLower(style);
  if (lower == "e164") {
    return Style::E164;
  }
  if (lower == "international" || lower == "intl") {
    return Style::International;
  }
  if (lower == "national") {
    return Style::National;
  }
  if (lower == "digits") {
    return Style::Digits;
  }
  throw std::invalid_argument(
      absl::StrCat("Unknown phone format style: '", style,
                   "' (expected 'e164', 'international', 'national', or 'digits')"));
}

namespace {

#ifdef XSEL_USE_LIBPHONENUMBER

using i18n::phonenumbers::PhoneNumber;
using i18n::phonenumbers::PhoneNumberUtil;

std::string format_libphone(const PhoneNumberUtil &util, const PhoneNumber &num,
                            Style style) {
  std::string out;
  switch (style) {
  case Style::E164:
    util.Format(num, PhoneNumberUtil::E164, &out);
    break;
  case Style::International:
    util.Format(num, PhoneNumberUtil::INTERNATIONAL, &out);
    break;
  case Style::National:
    util.Format(num, PhoneNumberUtil::NATIONAL, &out);
    break;
  case Style::Digits:
    util.Format(num, PhoneNumberUtil::E164, &out);
    if (!out.empty() && out.front() == '+') {
      out.erase(out.begin());
    }
    break;
  }
  return out;
}

#else // Light built-in implementation

using detail::CountryMetadata;

const re2::RE2 *get_cached_re2(std::string_view pattern) {
  if (pattern.empty()) {
    return nullptr;
  }
  static std::mutex mu;
  static absl::flat_hash_map<std::string_view, std::unique_ptr<re2::RE2>> cache;
  std::lock_guard<std::mutex> lock(mu);
  auto it = cache.find(pattern);
  if (it != cache.end()) {
    return it->second.get();
  }
  re2::RE2::Options opts;
  opts.set_log_errors(false);
  auto re = std::make_unique<re2::RE2>(pattern, opts);
  const re2::RE2 *ptr = re->ok() ? re.get() : nullptr;
  cache.emplace(pattern, std::move(re));
  return ptr;
}

bool validate_country_nsn(const CountryMetadata &meta, std::string_view nsn) {
  if (nsn.empty() || nsn.size() >= 32) {
    return false;
  }
  if (((meta.length_bitmask >> nsn.size()) & 1u) == 0) {
    return false;
  }
  if (!meta.leading_digits.empty()) {
    if (const auto *lead_re = get_cached_re2(meta.leading_digits)) {
      re2::StringPiece sp(nsn.data(), nsn.size());
      if (!re2::RE2::Consume(&sp, *lead_re)) {
        return false;
      }
    }
  }
  if (const auto *gen_re = get_cached_re2(meta.general_pattern)) {
    return re2::RE2::FullMatch(nsn, *gen_re);
  }
  return true;
}

std::string strip_scheme_and_ext(std::string_view raw) {
  std::string_view s = absl::StripAsciiWhitespace(raw);
  if (absl::StartsWithIgnoreCase(s, "tel://")) {
    s.remove_prefix(6);
  } else if (absl::StartsWithIgnoreCase(s, "tel:")) {
    s.remove_prefix(4);
  }

  std::string cleaned;
  cleaned.reserve(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (i + 2 < s.size() && s[i] == '%' && s[i + 1] == '2' &&
        (s[i + 2] == 'B' || s[i + 2] == 'b')) {
      cleaned.push_back('+');
      i += 2;
    } else {
      cleaned.push_back(s[i]);
    }
  }

  static const re2::RE2 kExtRe(R"((?i)(?:;|,|\s)+(?:ext\.?|x|#)\s*\d+\s*$)");
  re2::RE2::Replace(&cleaned, kExtRe, "");
  return std::string(absl::StripAsciiWhitespace(cleaned));
}

bool looks_like_iso_date(std::string_view s) {
  static const re2::RE2 kIsoDateRe(R"(^\d{4}[-/]\d{1,2}[-/]\d{1,2}$)");
  return re2::RE2::FullMatch(s, kIsoDateRe);
}

std::string format_matched(const CountryMetadata &meta, std::string_view nsn,
                           Style style) {
  const std::string cc = std::to_string(meta.calling_code);
  switch (style) {
  case Style::E164:
    return absl::StrCat("+", cc, nsn);
  case Style::Digits:
    return absl::StrCat(cc, nsn);
  case Style::National:
  case Style::International: {
    const std::string_view rule =
        (style == Style::International && !meta.intl_format_rule.empty())
            ? meta.intl_format_rule
            : meta.format_rule;
    if (!meta.format_pattern.empty() && !rule.empty()) {
      if (const auto *fmt_re = get_cached_re2(meta.format_pattern)) {
        std::string formatted(nsn);
        if (re2::RE2::FullMatch(nsn, *fmt_re) &&
            re2::RE2::Replace(&formatted, *fmt_re, rule)) {
          return (style == Style::International)
                     ? absl::StrCat("+", cc, " ", formatted)
                     : formatted;
        }
      }
    }
    return (style == Style::International) ? absl::StrCat("+", cc, " ", nsn)
                                           : std::string(nsn);
  }
  }
  return absl::StrCat("+", cc, nsn);
}

std::optional<std::string>
parse_and_format_light(std::string_view input, std::string_view default_country,
                       Style style) {
  const std::string cleaned = strip_scheme_and_ext(input);
  if (cleaned.empty() || looks_like_iso_date(cleaned)) {
    return std::nullopt;
  }

  bool has_plus = false;
  std::string digits;
  digits.reserve(cleaned.size());
  for (std::size_t i = 0; i < cleaned.size(); ++i) {
    const unsigned char ch = static_cast<unsigned char>(cleaned[i]);
    if (ch == '+' && digits.empty()) {
      has_plus = true;
    } else if (std::isdigit(ch)) {
      digits.push_back(static_cast<char>(ch));
    } else if (std::isalpha(ch)) {
      return std::nullopt;
    }
  }

  if (digits.size() < 4 || digits.size() > 17) {
    return std::nullopt;
  }

  if (!has_plus && digits.size() >= 9 && absl::StartsWith(digits, "00")) {
    digits.erase(0, 2);
    has_plus = true;
  }

  const std::string def_region = absl::AsciiStrToUpper(default_country);

  auto try_calling_code =
      [&](std::string_view full_digits) -> std::optional<std::string> {
    for (std::size_t cc_len = 1; cc_len <= 3 && cc_len < full_digits.size();
         ++cc_len) {
      uint16_t cc = 0;
      for (std::size_t i = 0; i < cc_len; ++i) {
        cc = static_cast<uint16_t>(cc * 10 + (full_digits[i] - '0'));
      }
      const auto candidates = detail::find_countries_by_calling_code(cc);
      if (candidates.empty()) {
        continue;
      }
      const std::string_view nsn = full_digits.substr(cc_len);
      const CountryMetadata *best = nullptr;
      for (const auto &idx : candidates) {
        const auto &meta = detail::kCountriesByRegion[idx.country_index];
        if (!validate_country_nsn(meta, nsn)) {
          continue;
        }
        if (meta.region == def_region) {
          return format_matched(meta, nsn, style);
        }
        if (meta.is_main_country || best == nullptr) {
          best = &meta;
        }
      }
      if (best != nullptr) {
        return format_matched(*best, nsn, style);
      }
    }
    return std::nullopt;
  };

  if (has_plus) {
    return try_calling_code(digits);
  }

  const CountryMetadata *def_meta = detail::find_country_by_region(def_region);
  if (def_meta != nullptr) {
    std::string_view nsn = digits;
    if (!def_meta->national_prefix.empty() &&
        absl::StartsWith(nsn, def_meta->national_prefix) &&
        !validate_country_nsn(*def_meta, nsn)) {
      const std::string_view stripped =
          nsn.substr(def_meta->national_prefix.size());
      if (validate_country_nsn(*def_meta, stripped)) {
        return format_matched(*def_meta, stripped, style);
      }
    }
    if (validate_country_nsn(*def_meta, nsn)) {
      return format_matched(*def_meta, nsn, style);
    }
    const std::string cc_str = std::to_string(def_meta->calling_code);
    if (absl::StartsWith(nsn, cc_str)) {
      const std::string_view without_cc = nsn.substr(cc_str.size());
      if (validate_country_nsn(*def_meta, without_cc)) {
        return format_matched(*def_meta, without_cc, style);
      }
    }
  }

  return std::nullopt;
}

#endif // XSEL_USE_LIBPHONENUMBER

} // namespace

std::optional<std::string> format_phone(std::string_view input,
                                        std::string_view default_country,
                                        Style style) {
#ifdef XSEL_USE_LIBPHONENUMBER
  const auto *util = PhoneNumberUtil::GetInstance();
  PhoneNumber num;
  const std::string region = absl::AsciiStrToUpper(default_country);
  if (util->Parse(std::string(input), region, &num) !=
          PhoneNumberUtil::NO_PARSING_ERROR ||
      !util->IsValidNumber(num)) {
    return std::nullopt;
  }
  return format_libphone(*util, num, style);
#else
  return parse_and_format_light(input, default_country, style);
#endif
}

std::vector<std::string> extract_phones(std::string_view text,
                                        std::string_view default_country,
                                        Style style, bool deduplicate) {
  std::vector<std::string> out;
  absl::flat_hash_set<std::string> seen;

  auto push_if_new = [&](std::string formatted) {
    if (!deduplicate || seen.insert(formatted).second) {
      out.push_back(std::move(formatted));
    }
  };

#ifdef XSEL_USE_LIBPHONENUMBER
  const auto *util = PhoneNumberUtil::GetInstance();
  const std::string text_str(text);
  const std::string region = absl::AsciiStrToUpper(default_country);
  i18n::phonenumbers::PhoneNumberMatcher matcher(
      *util, text_str, region, i18n::phonenumbers::PhoneNumberMatcher::VALID,
      500);
  i18n::phonenumbers::PhoneNumberMatch match;
  while (matcher.HasNext()) {
    matcher.Next(&match);
    push_if_new(format_libphone(*util, match.number(), style));
  }
#else
  static const re2::RE2 kCandidateRe(
      R"((?i)((?:tel:)?(?:\+?\d[\d\s().-]{6,22}\d)(?:\s*(?:ext\.?|x|#)\s*\d{1,6})?))");
  re2::StringPiece input(text.data(), text.size());
  re2::StringPiece candidate;
  while (re2::RE2::FindAndConsume(&input, kCandidateRe, &candidate)) {
    if (auto formatted = parse_and_format_light(
            std::string_view(candidate.data(), candidate.size()),
            default_country, style)) {
      push_if_new(std::move(*formatted));
    }
  }
#endif
  return out;
}

} // namespace xsel::phone

#endif // XSEL_USE_PHONE
