#include "common/ahocorasick.hpp"
#include "common/fuzzy.hpp"
#include "common/number_parse.hpp"
#include "common/uri_utils.hpp"
#include "common/utf.hpp"
#include "fuzz_common.hpp"

#ifdef XSEL_USE_AES
#include "common/aes128.hpp"
#endif
#ifdef XSEL_USE_PHONE
#include "scraper/steps/phone_backend.hpp"
#endif

#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == nullptr || size <= 1u || size > xsel::fuzz::kMaxFuzzInputSize) {
    return 0;
  }

  const uint8_t selector = data[0];
  std::string_view cursor(reinterpret_cast<const char *>(data + 1u), size - 1u);
  std::string_view a = xsel::fuzz::consume_delimited(cursor, '\0');
  std::string_view b = cursor;

  try {
    switch (selector % 7u) {
    case 0: { // UTF-8 validation & iteration
      (void)utf8_check_string(a.data(), a.size());
      const char *p = a.data();
      size_t rem = a.size();
      while (rem > 0) {
        int32_t cp = 0;
        const char *next = utf8_iterate(p, rem, &cp);
        if (!next || next <= p) {
          break;
        }
        char enc[4];
        size_t enc_len = 0;
        (void)utf8_encode(cp, enc, &enc_len);
        const auto step = static_cast<size_t>(next - p);
        if (step > rem) {
          break;
        }
        p = next;
        rem -= step;
      }
      break;
    }
    case 1: { // URI parse + save + resolve
      auto parsed = xsel::common::parse_uri(a);
      if (parsed) {
        (void)xsel::common::save_uri(*parsed);
      }
      (void)xsel::common::resolve_uri(a, b);
      break;
    }
    case 2: { // Aho-Corasick multi-pattern search
      AhoCorasick ac;
      auto patterns = xsel::fuzz::split_on_delim(a, '\n', 32u);
      for (std::string_view pat : patterns) {
        if (!pat.empty() && pat.size() <= 128u) {
          ac.AddPattern(pat);
        }
      }
      ac.Compile();
      AhoCorasick::MatchList matches;
      (void)ac.Find(b, matches);
      break;
    }
    case 3: { // Fuzzy matching
      const bool case_sens = (selector & 0x08u) != 0u;
      (void)xsel::common::decode_codepoints(a, case_sens);
      (void)xsel::common::fuzzy_similarity(
          a, b, xsel::common::FuzzyAlgo::JaroWinkler, case_sens);
      (void)xsel::common::fuzzy_similarity(
          a, b, xsel::common::FuzzyAlgo::Levenshtein, case_sens);
      break;
    }
    case 4: { // Number parsing & formatting
      double d = 0.0;
      if (xsel::common::parse_double(a, d)) {
        (void)xsel::common::format_double_short(d);
      }
      break;
    }
    case 5: { // AES-128-CBC decrypt (when enabled)
#ifdef XSEL_USE_AES
      std::array<uint8_t, 16> key{};
      std::array<uint8_t, 16> iv{};
      for (size_t i = 0; i < 16u && i < a.size(); ++i) {
        key[i] = static_cast<uint8_t>(a[i]);
      }
      for (size_t i = 0; i < 16u && (i + 16u) < a.size(); ++i) {
        iv[i] = static_cast<uint8_t>(a[i + 16u]);
      }
      const bool unpad = (selector & 0x10u) != 0u;
      (void)xsel::common::aes128_cbc_decrypt(b, key, iv, unpad);
#endif
      break;
    }
    case 6: { // Phone format & extract (when enabled)
#ifdef XSEL_USE_PHONE
      const char *countries[] = {"US", "BR", "GB", "DE", "JP"};
      const char *cc = countries[(selector >> 3) % 5u];
      (void)xsel::phone::format_phone(a, cc, xsel::phone::Style::E164);
      (void)xsel::phone::extract_phones(b, cc, xsel::phone::Style::E164, true);
#endif
      break;
    }
    }
  } catch (const std::exception &) {
    // Expected invalid input exceptions are fine.
  }
  return 0;
}
