#include "scraper/steps/text_steps.hpp"
#include "scraper/merge.hpp"
#ifdef XSEL_USE_AES
#include "common/aes128.hpp"
#endif
#include "common/fuzzy.hpp"
#include "common/hex_utils.hpp"
#include "common/number_parse.hpp"
#include "common/string_utils.hpp"
#include "common/utf.hpp"
#include <absl/strings/ascii.h>
#include <absl/strings/escaping.h>
#include <absl/strings/match.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <lxml2-query.h>
#include <memory>
#include <re2/re2.h>
#include <stdexcept>
#include <utf8proc.h>

namespace scraper {

namespace detail {

void trim_in_place(std::string &value) {
  constexpr std::string_view kWhitespace = " \t\n\r\f\v";
  const auto str_begin = value.find_first_not_of(kWhitespace);
  if (str_begin == std::string::npos) {
    value.clear();
    return;
  }
  const auto str_end = value.find_last_not_of(kWhitespace);
  value.erase(str_end + 1);
  if (str_begin > 0) {
    value.erase(0, str_begin);
  }
}

std::vector<std::string> split_string(std::string_view s,
                                      std::string_view delimiter,
                                      bool skip_empty_parts) {
  std::vector<std::string> result;
  if (delimiter.empty()) {
    if (!s.empty() || !skip_empty_parts) {
      result.emplace_back(s);
    }
    return result;
  }
  size_t pos = 0;
  while (pos <= s.size()) {
    const size_t next = s.find(delimiter, pos);
    const size_t end = (next == std::string_view::npos) ? s.size() : next;
    std::string_view part = s.substr(pos, end - pos);
    if (!skip_empty_parts || !part.empty()) {
      result.emplace_back(part);
    }
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + delimiter.size();
  }
  return result;
}

std::string url_unescape(std::string_view escaped_url) {
  return xsel::common::percent_decode(escaped_url, false);
}

} // namespace detail

void TrimStep::apply(Node, std::vector<std::string> &values, jsoncons::json &) {
  for (auto &v : values) {
    detail::trim_in_place(v);
  }
}

void StripStep::apply(Node, std::vector<std::string> &values, jsoncons::json &) {
  for (auto &v : values) {
    v = normalizeHtmlText(v);
  }
}

void LowerStep::apply(Node, std::vector<std::string> &values, jsoncons::json &) {
  for (auto &v : values) {
    v = toLower(v);
  }
}

void UpperStep::apply(Node, std::vector<std::string> &values, jsoncons::json &) {
  for (auto &v : values) {
    v = toUpper(v);
  }
}

void ReplaceStep::apply(Node, std::vector<std::string> &values,
                        jsoncons::json &) {
  if (from_str_.empty())
    return;
  if (first_only_) {
    for (auto &v : values) {
      const size_t pos = v.find(from_str_);
      if (pos != std::string::npos) {
        v.replace(pos, from_str_.size(), to_str_);
      }
    }
    return;
  }
  for (auto &v : values) {
    size_t pos = 0;
    while ((pos = v.find(from_str_, pos)) != std::string::npos) {
      v.replace(pos, from_str_.size(), to_str_);
      pos += to_str_.size();
    }
  }
}

SplitStep::SplitStep(std::string_view delimiter, bool keep_empty_parts)
    : delimiter_(delimiter), skip_empty_parts_(!keep_empty_parts) {
  if (delimiter_.empty()) {
    throw std::runtime_error("split: delimiter cannot be empty.");
  }
}

void SplitStep::apply(Node, std::vector<std::string> &values,
                      jsoncons::json &) {
  std::vector<std::string> out;
  for (const auto &v : values) {
    auto parts = detail::split_string(v, delimiter_, skip_empty_parts_);
    out.insert(out.end(), std::make_move_iterator(parts.begin()),
               std::make_move_iterator(parts.end()));
  }
  values = std::move(out);
}

void JoinStep::apply(Node, std::vector<std::string> &values, jsoncons::json &) {
  if (values.empty())
    return;
  size_t total_len = delimiter_.size() * (values.size() - 1);
  for (const auto &v : values) {
    total_len += v.size();
  }
  std::string joined;
  joined.reserve(total_len);
  for (size_t i = 0; i < values.size(); ++i) {
    if (i > 0)
      joined += delimiter_;
    joined += values[i];
  }
  values.clear();
  values.push_back(std::move(joined));
}

void PrependStep::apply(Node, std::vector<std::string> &values,
                        jsoncons::json &) {
  for (auto &v : values) {
    v.insert(0, prefix_str_);
  }
}

void AppendStep::apply(Node, std::vector<std::string> &values,
                       jsoncons::json &) {
  for (auto &v : values) {
    v.append(suffix_str_);
  }
}

void RemoveEmptyStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  values.erase(std::remove_if(values.begin(), values.end(),
                              [this](std::string &s) {
                                if (also_trim_) {
                                  detail::trim_in_place(s);
                                }
                                return s.empty();
                              }),
               values.end());
}

void SubstringStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  for (auto &v : values) {
    const size_t n = v.size();
    size_t start = 0;
    if (start_pos_ >= 0) {
      start = static_cast<size_t>(start_pos_);
    } else {
      const size_t offset = static_cast<size_t>(-static_cast<int64_t>(start_pos_));
      start = (offset >= n) ? 0 : (n - offset);
    }
    if (start >= n) {
      v.clear();
      continue;
    }
    size_t count = n - start;
    if (length_.has_value()) {
      if (*length_ == 0) {
        v.clear();
        continue;
      }
      if (*length_ > 0) {
        count = std::min(static_cast<size_t>(*length_), n - start);
      } else {
        const size_t trim_end =
            static_cast<size_t>(-static_cast<int64_t>(*length_));
        const size_t end = (trim_end >= n) ? 0 : (n - trim_end);
        count = (end > start) ? (end - start) : 0;
      }
    }
    v = v.substr(start, count);
  }
}

void UnescapeStep::apply(Node, std::vector<std::string> &values,
                         jsoncons::json &) {
  for (auto &v : values) {
    std::string decoded;
    decoded.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
      if (v[i] == '\\' && i + 1 < v.size()) {
        const char next = v[i + 1];
        if (next == 'n') {
          decoded += '\n';
          ++i;
          continue;
        }
        if (next == 'r') {
          decoded += '\r';
          ++i;
          continue;
        }
        if (next == 't') {
          decoded += '\t';
          ++i;
          continue;
        }
        if (next == 'b') {
          decoded += '\b';
          ++i;
          continue;
        }
        if (next == 'f') {
          decoded += '\f';
          ++i;
          continue;
        }
        if (next == '\\' || next == '"' || next == '\'' || next == '/') {
          decoded += next;
          ++i;
          continue;
        }
        if (next == 'u' && i + 5 < v.size()) {
          const int cp = xsel::common::parse_hex_4(v, i + 2);
          if (cp >= 0) {
            uint32_t codepoint = static_cast<uint32_t>(cp);
            if (codepoint >= 0xD800 && codepoint <= 0xDBFF &&
                i + 11 < v.size() && v[i + 6] == '\\' && v[i + 7] == 'u') {
              const int low = xsel::common::parse_hex_4(v, i + 8);
              if (low >= 0xDC00 && low <= 0xDFFF) {
                codepoint =
                    0x10000 + (((codepoint - 0xD800) << 10) |
                               (static_cast<uint32_t>(low) - 0xDC00));
                i += 6;
              }
            }
            xsel::common::append_utf8_codepoint(decoded, codepoint);
            i += 5;
            continue;
          }
        }
      }
      decoded += v[i];
    }
    v = url_decode_ ? detail::url_unescape(decoded) : std::move(decoded);
  }
}

void StripCommentsStep::apply(Node, std::vector<std::string> &values,
                              jsoncons::json &) {
  for (auto &v : values) {
    v = xsel::common::strip_c_comments(v, multiline_, single_line_, false);
  }
}

void StripTagsStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  for (auto &v : values) {
    std::string out;
    out.reserve(v.size());
    bool in_tag = false;
    char quote = '\0';
    for (size_t i = 0; i < v.size(); ++i) {
      const char c = v[i];
      if (in_tag) {
        if (quote != '\0') {
          if (c == quote) {
            quote = '\0';
          }
        } else if (c == '"' || c == '\'') {
          quote = c;
        } else if (c == '>') {
          in_tag = false;
        }
      } else {
        if (c == '<') {
          in_tag = true;
          quote = '\0';
        } else {
          out.push_back(c);
        }
      }
    }
    v = std::move(out);
  }
}

void Base64EncodeStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  for (auto &v : values) {
    v = urlsafe_ ? absl::WebSafeBase64Escape(v) : absl::Base64Escape(v);
  }
}

void Base64DecodeStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  for (auto &v : values) {
    std::string decoded;
    const bool ok = urlsafe_ ? absl::WebSafeBase64Unescape(v, &decoded)
                             : absl::Base64Unescape(v, &decoded);
    if (!ok) {
      throw std::runtime_error("base64_decode: invalid base64 input");
    }
    v = std::move(decoded);
  }
}

namespace {

uint64_t fnv1a_64(std::string_view data) noexcept {
  uint64_t h = 14695981039346656037ULL;
  for (char raw_c : data) {
    h ^= static_cast<uint64_t>(static_cast<unsigned char>(raw_c));
    h *= 1099511628211ULL;
  }
  return h;
}

std::array<uint8_t, 32> sha256_bytes(std::string_view data) {
  static constexpr std::array<uint32_t, 64> K = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
      0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
      0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
      0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
      0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
      0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
      0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
      0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
      0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
      0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
      0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
      0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
      0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

  auto rotr = [](uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32u - n));
  };

  std::array<uint32_t, 8> H = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
                               0xa54ff53au, 0x510e527fu, 0x9b05688cu,
                               0x1f83d9abu, 0x5be0cd19u};

  const uint64_t bit_len = static_cast<uint64_t>(data.size()) * 8ULL;
  const size_t full_blocks = data.size() / 64u;
  const size_t rem = data.size() % 64u;
  // Tail is at most 2 blocks (128 bytes): remaining bytes + 0x80 + padding + 8-byte len
  uint8_t tail[128]{};
  if (rem > 0) {
    std::memcpy(tail, data.data() + full_blocks * 64u, rem);
  }
  tail[rem] = 0x80u;
  const size_t tail_len = (rem < 56u) ? 64u : 128u;
  for (int i = 0; i < 8; ++i) {
    tail[tail_len - 8u + static_cast<size_t>(i)] =
        static_cast<uint8_t>((bit_len >> ((7 - i) * 8)) & 0xFFu);
  }

  const size_t total_blocks = full_blocks + tail_len / 64u;
  for (size_t blk = 0; blk < total_blocks; ++blk) {
    const uint8_t *block =
        (blk < full_blocks)
            ? reinterpret_cast<const uint8_t *>(data.data() + blk * 64u)
            : (tail + (blk - full_blocks) * 64u);
    std::array<uint32_t, 64> W{};
    for (size_t t = 0; t < 16u; ++t) {
      const size_t j = t * 4u;
      W[t] = (static_cast<uint32_t>(block[j]) << 24) |
             (static_cast<uint32_t>(block[j + 1]) << 16) |
             (static_cast<uint32_t>(block[j + 2]) << 8) |
             static_cast<uint32_t>(block[j + 3]);
    }
    for (size_t t = 16u; t < 64u; ++t) {
      const uint32_t s0 = rotr(W[t - 15], 7) ^ rotr(W[t - 15], 18) ^ (W[t - 15] >> 3);
      const uint32_t s1 = rotr(W[t - 2], 17) ^ rotr(W[t - 2], 19) ^ (W[t - 2] >> 10);
      W[t] = W[t - 16] + s0 + W[t - 7] + s1;
    }
    uint32_t a = H[0], b = H[1], c = H[2], d = H[3];
    uint32_t e = H[4], f = H[5], g = H[6], h = H[7];
    for (size_t t = 0; t < 64u; ++t) {
      const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t temp1 = h + S1 + ch + K[t] + W[t];
      const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t temp2 = S0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    H[0] += a;
    H[1] += b;
    H[2] += c;
    H[3] += d;
    H[4] += e;
    H[5] += f;
    H[6] += g;
    H[7] += h;
  }

  std::array<uint8_t, 32> digest{};
  for (size_t i = 0; i < 8u; ++i) {
    digest[i * 4 + 0] = static_cast<uint8_t>((H[i] >> 24) & 0xFFu);
    digest[i * 4 + 1] = static_cast<uint8_t>((H[i] >> 16) & 0xFFu);
    digest[i * 4 + 2] = static_cast<uint8_t>((H[i] >> 8) & 0xFFu);
    digest[i * 4 + 3] = static_cast<uint8_t>(H[i] & 0xFFu);
  }
  return digest;
}

} // namespace

HashStep::HashStep(std::string_view algo) {
  static constexpr std::array<std::pair<std::string_view, Algo>, 4> kAlgos = {{
      {"fnv1a64", Algo::Fnv1a64},
      {"fnv1a", Algo::Fnv1a64},
      {"sha256", Algo::Sha256},
      {"sha-256", Algo::Sha256},
  }};
  for (const auto &[name, val] : kAlgos) {
    if (absl::EqualsIgnoreCase(algo, name)) {
      algo_ = val;
      return;
    }
  }
  throw std::runtime_error("hash: unknown algorithm '" + std::string(algo) +
                           "' (expected 'fnv1a64' or 'sha256')");
}

void HashStep::apply(Node, std::vector<std::string> &values,
                     jsoncons::json &) {
  for (auto &v : values) {
    if (algo_ == Algo::Fnv1a64) {
      const uint64_t h = fnv1a_64(v);
      std::array<uint8_t, 8> bytes{};
      for (int i = 0; i < 8; ++i) {
        bytes[i] = static_cast<uint8_t>((h >> ((7 - i) * 8)) & 0xFFu);
      }
      v = xsel::common::bytes_to_hex(bytes);
    } else {
      const auto digest = sha256_bytes(v);
      v = xsel::common::bytes_to_hex(digest);
    }
  }
}

namespace {

std::string run_utf8proc(std::string_view input, utf8proc_option_t options) {
  if (input.empty()) {
    return {};
  }
  utf8proc_uint8_t *mapped = nullptr;
  const utf8proc_ssize_t len = utf8proc_map(
      reinterpret_cast<const utf8proc_uint8_t *>(input.data()),
      static_cast<utf8proc_ssize_t>(input.size()), &mapped, options);
  std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)> guard(mapped,
                                                                &std::free);
  if (len < 0 || !mapped) {
    throw std::runtime_error(std::string("unicode_normalize: ") +
                             utf8proc_errmsg(len));
  }
  return std::string(reinterpret_cast<const char *>(mapped),
                     static_cast<size_t>(len));
}

} // namespace

UnicodeNormalizeStep::UnicodeNormalizeStep(std::string_view form) {
  static constexpr std::array<std::pair<std::string_view, Form>, 4> kForms = {{
      {"NFC", Form::NFC},
      {"NFD", Form::NFD},
      {"NFKC", Form::NFKC},
      {"NFKD", Form::NFKD},
  }};
  for (const auto &[name, val] : kForms) {
    if (absl::EqualsIgnoreCase(form, name)) {
      form_ = val;
      return;
    }
  }
  throw std::invalid_argument("unicode_normalize: unknown form '" +
                              std::string(form) +
                              "' (expected NFC, NFD, NFKC, or NFKD)");
}

void UnicodeNormalizeStep::apply(Node, std::vector<std::string> &values,
                                 jsoncons::json &) {
  utf8proc_option_t opts = UTF8PROC_STABLE;
  switch (form_) {
  case Form::NFC:
    opts = static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPOSE);
    break;
  case Form::NFD:
    opts = static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_DECOMPOSE);
    break;
  case Form::NFKC:
    opts = static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPAT |
                                          UTF8PROC_COMPOSE);
    break;
  case Form::NFKD:
    opts = static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPAT |
                                          UTF8PROC_DECOMPOSE);
    break;
  }
  for (auto &v : values) {
    v = run_utf8proc(v, opts);
  }
}

void StripAccentsStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  const auto opts = static_cast<utf8proc_option_t>(
      UTF8PROC_STABLE | UTF8PROC_DECOMPOSE | UTF8PROC_STRIPMARK);
  for (auto &v : values) {
    v = run_utf8proc(v, opts);
  }
}

FuzzyFilterStep::FuzzyFilterStep(std::string_view query, double threshold,
                                 std::string_view algo, bool case_sensitive,
                                 bool sort_by_score)
    : query_(query), threshold_(threshold), algo_(algo),
      case_sensitive_(case_sensitive), sort_by_score_(sort_by_score) {
  (void)xsel::common::parse_fuzzy_algo(algo_);
}

void FuzzyFilterStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  const auto algo = xsel::common::parse_fuzzy_algo(algo_);
  struct Scored {
    std::string value;
    double score;
  };
  std::vector<Scored> kept;
  kept.reserve(values.size());
  for (auto &v : values) {
    const double score =
        xsel::common::fuzzy_similarity(v, query_, algo, case_sensitive_);
    if (score >= threshold_) {
      kept.push_back({std::move(v), score});
    }
  }
  if (sort_by_score_) {
    std::stable_sort(kept.begin(), kept.end(),
                     [](const Scored &a, const Scored &b) {
                       return a.score > b.score;
                     });
  }
  values.clear();
  values.reserve(kept.size());
  for (auto &item : kept) {
    values.push_back(std::move(item.value));
  }
}

SimilarityStep::SimilarityStep(std::string_view query, std::string_view algo,
                               bool case_sensitive, std::string_view key)
    : query_(query), algo_(algo), case_sensitive_(case_sensitive), key_(key) {
  (void)xsel::common::parse_fuzzy_algo(algo_);
}

void SimilarityStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  const auto algo = xsel::common::parse_fuzzy_algo(algo_);
  std::vector<double> scores;
  scores.reserve(values.size());
  for (const auto &v : values) {
    scores.push_back(
        xsel::common::fuzzy_similarity(v, query_, algo, case_sensitive_));
  }
  if (!key_.empty()) {
    if (!scores.empty()) {
      if (scores.size() == 1) {
        insert_into_json(dict, key_, jsoncons::json(scores.front()));
      } else {
        jsoncons::json arr = jsoncons::json::array();
        for (double s : scores) {
          arr.push_back(s);
        }
        insert_into_json(dict, key_, std::move(arr));
      }
    }
    values.clear();
  } else {
    for (size_t i = 0; i < values.size(); ++i) {
      values[i] = xsel::common::format_double_short(scores[i]);
    }
  }
}

void MapValuesStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  for (auto &v : values) {
    const auto it = mapping_.find(v);
    if (it != mapping_.end()) {
      v = it->second;
    } else if (default_val_.has_value()) {
      v = *default_val_;
    }
  }
}

namespace {

std::string decode_html_entities_str(std::string_view input) {
  static const absl::flat_hash_map<std::string_view, std::string_view>
      kNamedEntities = {
          {"amp", "&"},        {"lt", "<"},         {"gt", ">"},
          {"quot", "\""},      {"apos", "'"},       {"#39", "'"},
          {"nbsp", "\xC2\xA0"}, {"ndash", "\xE2\x80\x93"},
          {"mdash", "\xE2\x80\x94"}, {"hellip", "\xE2\x80\xA6"},
          {"copy", "\xC2\xA9"}, {"reg", "\xC2\xAE"},
          {"trade", "\xE2\x84\xA2"}, {"laquo", "\xC2\xAB"},
          {"raquo", "\xC2\xBB"}, {"lsquo", "\xE2\x80\x98"},
          {"rsquo", "\xE2\x80\x99"}, {"ldquo", "\xE2\x80\x9C"},
          {"rdquo", "\xE2\x80\x9D"}, {"bull", "\xE2\x80\xA2"},
          {"middot", "\xC2\xB7"}, {"euro", "\xE2\x82\xAC"},
          {"pound", "\xC2\xA3"}, {"yen", "\xC2\xA5"},
          {"cent", "\xC2\xA2"}, {"times", "\xC3\x97"},
          {"divide", "\xC3\xB7"}, {"plusmn", "\xC2\xB1"},
      };

  std::string out;
  out.reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    if (input[i] != '&') {
      out.push_back(input[i]);
      continue;
    }
    const size_t semi = input.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 16) {
      out.push_back('&');
      continue;
    }
    const std::string_view entity = input.substr(i + 1, semi - (i + 1));
    if (entity.empty()) {
      out.push_back('&');
      continue;
    }
    if (entity[0] == '#') {
      uint32_t cp = 0;
      bool valid = false;
      if (entity.size() > 2 && (entity[1] == 'x' || entity[1] == 'X')) {
        valid = true;
        for (size_t k = 2; k < entity.size(); ++k) {
          const char c = entity[k];
          uint32_t digit = 0;
          if (c >= '0' && c <= '9') {
            digit = static_cast<uint32_t>(c - '0');
          } else if (c >= 'a' && c <= 'f') {
            digit = static_cast<uint32_t>(c - 'a' + 10);
          } else if (c >= 'A' && c <= 'F') {
            digit = static_cast<uint32_t>(c - 'A' + 10);
          } else {
            valid = false;
            break;
          }
          if (cp > 0x10FFFFu / 16u) {
            valid = false;
            break;
          }
          cp = (cp << 4) | digit;
        }
      } else if (entity.size() > 1) {
        valid = true;
        for (size_t k = 1; k < entity.size(); ++k) {
          const char c = entity[k];
          if (c < '0' || c > '9') {
            valid = false;
            break;
          }
          cp = cp * 10u + static_cast<uint32_t>(c - '0');
          if (cp > 0x10FFFFu) {
            valid = false;
            break;
          }
        }
      }
      if (valid && cp > 0 &&
          xsel::common::try_append_utf8_codepoint(out, cp)) {
        i = semi;
        continue;
      }
    } else {
      const auto it = kNamedEntities.find(entity);
      if (it != kNamedEntities.end()) {
        out.append(it->second);
        i = semi;
        continue;
      }
    }
    out.push_back('&');
  }
  return out;
}

} // namespace

namespace detail {

std::vector<SrcsetCandidate> parse_srcset_candidates(std::string_view input) {
  std::vector<SrcsetCandidate> candidates;
  size_t i = 0;
  const size_t n = input.size();
  while (i < n) {
    while (i < n && (std::isspace(static_cast<unsigned char>(input[i])) ||
                     input[i] == ',')) {
      ++i;
    }
    if (i >= n) {
      break;
    }
    const size_t url_start = i;
    while (i < n && !std::isspace(static_cast<unsigned char>(input[i]))) {
      ++i;
    }
    std::string_view url = input.substr(url_start, i - url_start);
    bool trailing_comma = false;
    if (!url.empty() && url.back() == ',') {
      url.remove_suffix(1);
      trailing_comma = true;
    }

    double weight = 1.0;
    if (!trailing_comma) {
      while (i < n && std::isspace(static_cast<unsigned char>(input[i]))) {
        ++i;
      }
      const size_t desc_start = i;
      while (i < n && input[i] != ',') {
        ++i;
      }
      std::string_view desc =
          absl::StripAsciiWhitespace(input.substr(desc_start, i - desc_start));
      if (i < n && input[i] == ',') {
        ++i;
      }
      if (desc.size() >= 2) {
        const char unit = static_cast<char>(
            std::tolower(static_cast<unsigned char>(desc.back())));
        if (unit == 'w' || unit == 'x') {
          double val = 0.0;
          if (xsel::common::parse_double(desc.substr(0, desc.size() - 1), val) &&
              val > 0.0) {
            weight = val;
          }
        }
      }
    }

    if (!url.empty()) {
      candidates.push_back({std::string(url), weight});
    }
  }
  return candidates;
}

} // namespace detail

void UnescapeHtmlStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  for (auto &v : values) {
    if (v.find('&') != std::string::npos) {
      v = decode_html_entities_str(v);
    }
  }
}

ParseSrcsetStep::ParseSrcsetStep(std::string_view mode) {
  static constexpr std::array<std::pair<std::string_view, Mode>, 4> kModes = {{
      {"largest", Mode::Largest},
      {"best", Mode::Largest},
      {"smallest", Mode::Smallest},
      {"all", Mode::All},
  }};
  for (const auto &[name, val] : kModes) {
    if (absl::EqualsIgnoreCase(mode, name)) {
      mode_ = val;
      return;
    }
  }
  throw std::invalid_argument(
      "parse_srcset: unknown mode '" + std::string(mode) +
      "' (expected 'largest', 'best', 'smallest', or 'all')");
}

void ParseSrcsetStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  std::vector<std::string> out;
  for (const auto &v : values) {
    auto candidates = detail::parse_srcset_candidates(v);
    if (candidates.empty()) {
      continue;
    }
    if (mode_ == Mode::All) {
      for (auto &c : candidates) {
        out.push_back(std::move(c.url));
      }
    } else if (mode_ == Mode::Largest) {
      auto best = std::max_element(
          candidates.begin(), candidates.end(),
          [](const detail::SrcsetCandidate &a,
             const detail::SrcsetCandidate &b) {
            return a.weight < b.weight;
          });
      out.push_back(std::move(best->url));
    } else {
      auto best = std::min_element(
          candidates.begin(), candidates.end(),
          [](const detail::SrcsetCandidate &a,
             const detail::SrcsetCandidate &b) {
            return a.weight < b.weight;
          });
      out.push_back(std::move(best->url));
    }
  }
  values = std::move(out);
}

void CssUrlStep::apply(Node, std::vector<std::string> &values,
                       jsoncons::json &) {
  static const re2::RE2 kCssUrlRe(
      R"re((?i)url\(\s*(?:"([^"]*)"|'([^']*)'|([^)\s'"]+))\s*\))re");
  std::vector<std::string> out;
  for (const auto &v : values) {
    re2::StringPiece input(v);
    re2::StringPiece q1, q2, q3;
    while (re2::RE2::FindAndConsume(&input, kCssUrlRe, &q1, &q2, &q3)) {
      if (q1.data() != nullptr && !q1.empty()) {
        out.emplace_back(q1.data(), q1.size());
      } else if (q2.data() != nullptr && !q2.empty()) {
        out.emplace_back(q2.data(), q2.size());
      } else if (q3.data() != nullptr && !q3.empty()) {
        out.emplace_back(q3.data(), q3.size());
      }
    }
  }
  values = std::move(out);
}

namespace {

// Cloudflare email protection decoder.
// Credits: Usama Ejaz (https://usamaejaz.com/cloudflare-email-decoding/)
std::string decode_cf_email_str(std::string_view input) {
  std::string_view hex = input;
  constexpr std::string_view kMarker = "email-protection#";
  if (const auto pos = hex.find(kMarker); pos != std::string_view::npos) {
    hex = hex.substr(pos + kMarker.size());
  }
  std::string raw;
  if (hex.size() < 2 || !xsel::common::hex_decode(hex, raw)) {
    return std::string(input);
  }
  const unsigned char xor_key = static_cast<unsigned char>(raw[0]);
  std::string email;
  email.reserve(raw.size() - 1);
  for (size_t i = 1; i < raw.size(); ++i) {
    email.push_back(
        static_cast<char>(static_cast<unsigned char>(raw[i]) ^ xor_key));
  }
  return email;
}

} // namespace

void DecodeCfEmailStep::apply(Node, std::vector<std::string> &values,
                              jsoncons::json &) {
  for (auto &v : values) {
    v = decode_cf_email_str(v);
  }
}

void Rot13Step::apply(Node, std::vector<std::string> &values,
                      jsoncons::json &) {
  for (auto &v : values) {
    for (char &c : v) {
      if (c >= 'a' && c <= 'z') {
        c = static_cast<char>('a' + (c - 'a' + 13) % 26);
      } else if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>('A' + (c - 'A' + 13) % 26);
      }
    }
  }
}

void ReverseTextStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  for (auto &v : values) {
    v = xsel::common::reverse_utf8(v);
  }
}

#ifdef XSEL_USE_AES
DecryptAes128Step::DecryptAes128Step(std::string_view key, std::string_view iv,
                                     std::string_view encoding, bool unpad)
    : key_(xsel::common::parse_hex_16(key, "decrypt_aes128 key")),
      unpad_(unpad) {
  if (!iv.empty()) {
    iv_ = xsel::common::parse_hex_16(iv, "decrypt_aes128 iv");
  }
  const std::string enc_lower = absl::AsciiStrToLower(encoding);
  if (enc_lower == "raw" || enc_lower.empty()) {
    encoding_ = Encoding::Raw;
  } else if (enc_lower == "base64") {
    encoding_ = Encoding::Base64;
  } else if (enc_lower == "hex") {
    encoding_ = Encoding::Hex;
  } else {
    throw std::invalid_argument(
        "decrypt_aes128: encoding must be 'raw', 'base64', or 'hex'");
  }
}

void DecryptAes128Step::apply(Node, std::vector<std::string> &values,
                              jsoncons::json &) {
  for (auto &v : values) {
    std::string cipher;
    if (encoding_ == Encoding::Raw) {
      cipher = v;
    } else if (encoding_ == Encoding::Base64) {
      if (!absl::Base64Unescape(v, &cipher) &&
          !absl::WebSafeBase64Unescape(v, &cipher)) {
        throw std::runtime_error("decrypt_aes128: invalid base64 input");
      }
    } else {
      if (!xsel::common::hex_decode(v, cipher, /*allow_0x_prefix=*/true)) {
        throw std::runtime_error("decrypt_aes128: invalid hex input");
      }
    }
    v = xsel::common::aes128_cbc_decrypt(cipher, key_, iv_, unpad_);
  }
}
#endif

void TruncateStep::apply(Node, std::vector<std::string> &values,
                         jsoncons::json &) {
  for (auto &v : values) {
    if (v.empty()) {
      continue;
    }
    if (max_len_ == 0) {
      v.clear();
      continue;
    }
    const char *ptr = v.data();
    size_t remaining = v.size();
    size_t cp_count = 0;
    const char *cut_pos = nullptr;
    while (remaining > 0) {
      if (cp_count == max_len_) {
        cut_pos = ptr;
        break;
      }
      int32_t cp = 0;
      const char *next = utf8_iterate(ptr, remaining, &cp);
      if (next == nullptr) {
        // Invalid UTF-8 byte: advance by 1 byte safely.
        ++ptr;
        --remaining;
      } else {
        remaining -= static_cast<size_t>(next - ptr);
        ptr = next;
      }
      ++cp_count;
    }
    if (cut_pos != nullptr) {
      v.resize(static_cast<size_t>(cut_pos - v.data()));
      v.append(suffix_);
    }
  }
}

void StripControlCharsStep::apply(Node, std::vector<std::string> &values,
                                  jsoncons::json &) {
  for (auto &v : values) {
    std::string out;
    out.reserve(v.size());
    const char *ptr = v.data();
    size_t remaining = v.size();
    while (remaining > 0) {
      int32_t cp = 0;
      const char *next = utf8_iterate(ptr, remaining, &cp);
      if (next == nullptr) {
        // Preserve raw byte if invalid UTF-8? Skip control-range bytes.
        const unsigned char b = static_cast<unsigned char>(*ptr);
        if (b >= 0x20 && b != 0x7F) {
          out.push_back(*ptr);
        }
        ++ptr;
        --remaining;
        continue;
      }
      const size_t char_len = static_cast<size_t>(next - ptr);
      const utf8proc_category_t cat =
          utf8proc_category(static_cast<utf8proc_int32_t>(cp));
      const bool is_newline =
          (cp == '\n' || cp == '\r' || cp == '\t');
      const bool drop =
          (cat == UTF8PROC_CATEGORY_CC && !(keep_newlines_ && is_newline)) ||
          (cat == UTF8PROC_CATEGORY_CF);
      if (!drop) {
        out.append(ptr, char_len);
      }
      ptr = next;
      remaining -= char_len;
    }
    v = std::move(out);
  }
}

void HexEncodeStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  for (auto &v : values) {
    const auto *bytes = reinterpret_cast<const uint8_t *>(v.data());
    v = xsel::common::bytes_to_hex(std::span<const uint8_t>(bytes, v.size()));
  }
}

void HexDecodeStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  for (auto &v : values) {
    std::string decoded;
    if (!xsel::common::hex_decode(v, decoded, allow_0x_prefix_)) {
      throw std::runtime_error("hex_decode: invalid hexadecimal input");
    }
    v = std::move(decoded);
  }
}

HmacSha256Step::HmacSha256Step(std::string_view secret) {
  std::array<uint8_t, kBlockSize> key_block{};
  if (secret.size() > kBlockSize) {
    const auto hashed = sha256_bytes(secret);
    std::copy(hashed.begin(), hashed.end(), key_block.begin());
  } else {
    std::copy(secret.begin(), secret.end(), key_block.begin());
  }

  for (size_t i = 0; i < kBlockSize; ++i) {
    ipad_[i] = static_cast<uint8_t>(key_block[i] ^ 0x36);
    opad_[i] = static_cast<uint8_t>(key_block[i] ^ 0x5c);
  }
}

void HmacSha256Step::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &) {
  for (auto &v : values) {
    std::string inner_input;
    inner_input.reserve(kBlockSize + v.size());
    inner_input.append(reinterpret_cast<const char *>(ipad_.data()),
                       kBlockSize);
    inner_input.append(v);
    const auto inner_hash = sha256_bytes(inner_input);

    std::string outer_input;
    outer_input.reserve(kBlockSize + inner_hash.size());
    outer_input.append(reinterpret_cast<const char *>(opad_.data()),
                       kBlockSize);
    outer_input.append(reinterpret_cast<const char *>(inner_hash.data()),
                       inner_hash.size());
    const auto mac = sha256_bytes(outer_input);
    v = xsel::common::bytes_to_hex(mac);
  }
}

} // namespace scraper
