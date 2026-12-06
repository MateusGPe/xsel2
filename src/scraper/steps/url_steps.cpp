#include "common/string_utils.hpp"
#include "common/uri_utils.hpp"
#include "scraper/steps/url_steps.hpp"
#include <absl/container/flat_hash_map.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/str_join.h>
#include <absl/strings/str_split.h>
#include <array>
#include <charconv>
#include <limits>
#include <stdexcept>
#include <utility>

namespace scraper {

namespace {

std::pair<std::string_view, std::string_view>
split_query_pair(std::string_view pair) noexcept {
  const size_t eq = pair.find('=');
  if (eq == std::string_view::npos) {
    return {pair, {}};
  }
  return {pair.substr(0, eq), pair.substr(eq + 1)};
}

void trim_trailing_separator(std::string &out, std::string_view sep) {
  if (!sep.empty() && out.size() >= sep.size() &&
      out.compare(out.size() - sep.size(), sep.size(), sep) == 0) {
    out.resize(out.size() - sep.size());
  }
}

std::string decode_uri_component(std::string_view encoded) {
  if (encoded.empty()) {
    return "";
  }
  if (encoded.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    throw std::overflow_error("decode_uri_component: input exceeds INT_MAX");
  }
  return xsel::common::percent_decode(encoded, true);
}

std::string extract_raw_query(std::string_view url) {
  if (auto uri = xsel::common::parse_uri(url)) {
    return std::move(uri->query);
  }
  const size_t q = url.find('?');
  if (q == std::string_view::npos) {
    return {};
  }
  const size_t hash = url.find('#', q + 1);
  return std::string((hash == std::string_view::npos)
                         ? url.substr(q + 1)
                         : url.substr(q + 1, hash - (q + 1)));
}

bool glob_match(std::string_view pattern, std::string_view text) {
  size_t p = 0, t = 0;
  size_t star_p = std::string_view::npos, star_t = 0;
  while (t < text.size()) {
    if (p < pattern.size() && pattern[p] == '*') {
      star_p = p++;
      star_t = t;
    } else if (p < pattern.size() && pattern[p] == text[t]) {
      ++p;
      ++t;
    } else if (star_p != std::string_view::npos) {
      p = star_p + 1;
      t = ++star_t;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*') {
    ++p;
  }
  return p == pattern.size();
}

bool matches_any_glob(const std::vector<std::string> &patterns,
                      std::string_view key) {
  for (const auto &pat : patterns) {
    if (glob_match(pat, key)) {
      return true;
    }
  }
  return false;
}

bool domain_matches(std::string_view host, std::string_view pattern) {
  if (pattern.empty()) {
    return false;
  }
  if (host == pattern) {
    return true;
  }
  return host.size() > pattern.size() &&
         host[host.size() - pattern.size() - 1] == '.' &&
         host.ends_with(pattern);
}

bool any_domain_matches(const std::vector<std::string> &patterns,
                        std::string_view host) {
  for (const auto &pat : patterns) {
    if (domain_matches(host, pat)) {
      return true;
    }
  }
  return false;
}

struct ParsedOrigin {
  std::string scheme;
  std::string host;
  int port = 0;
  bool valid = false;
};

ParsedOrigin parse_url_origin(std::string_view url) {
  ParsedOrigin out;
  auto uri = xsel::common::parse_uri(url);
  if (!uri) {
    return out;
  }
  if (!uri->scheme.empty()) {
    out.scheme = absl::AsciiStrToLower(uri->scheme);
    if (!uri->host.empty()) {
      out.host = absl::AsciiStrToLower(uri->host);
      if (!uri->port.empty()) {
        int p = 0;
        const auto [ptr, ec] = std::from_chars(
            uri->port.data(), uri->port.data() + uri->port.size(), p);
        if (ec != std::errc() || ptr != uri->port.data() + uri->port.size() ||
            p < 0 || p > 65535) {
          return {};
        }
        out.port = p;
      }
    }
    out.valid = true;
  }
  return out;
}

} // namespace

void ResolveUrlStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &) {
  if (base_url_.empty()) {
    return;
  }
  for (auto &v : values) {
    if (v.empty()) {
      continue;
    }
    v = xsel::common::resolve_uri(v, base_url_);
  }
}

UrlPartStep::UrlPartStep(std::string_view part) {
  static constexpr std::array<std::pair<std::string_view, Part>, 6> kParts = {{
      {"scheme", Part::Scheme},
      {"host", Part::Host},
      {"port", Part::Port},
      {"path", Part::Path},
      {"query", Part::Query},
      {"fragment", Part::Fragment},
  }};
  for (const auto &[name, val] : kParts) {
    if (absl::EqualsIgnoreCase(part, name)) {
      part_ = val;
      return;
    }
  }
  throw std::runtime_error("Unknown URL part: " + std::string(part));
}

void UrlPartStep::apply(Node, std::vector<std::string> &values,
                        jsoncons::json &) {
  for (auto &v : values) {
    auto uri = xsel::common::parse_uri(v);
    if (!uri) {
      v.clear();
      continue;
    }
    switch (part_) {
    case Part::Scheme:
      v = std::move(uri->scheme);
      break;
    case Part::Host:
      v = std::move(uri->host);
      break;
    case Part::Port:
      v = std::move(uri->port);
      break;
    case Part::Path:
      v = std::move(uri->path);
      break;
    case Part::Query:
      v = std::move(uri->query);
      break;
    case Part::Fragment:
      v = std::move(uri->fragment);
      break;
    }
  }
}

void QueryParamStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &) {
  for (auto &v : values) {
    const std::string raw_q = extract_raw_query(v);
    if (raw_q.empty()) {
      v = default_val_;
      continue;
    }

    std::string found = default_val_;
    for (std::string_view pair :
         absl::StrSplit(raw_q, '&', absl::SkipEmpty())) {
      const auto [raw_k, raw_val] = split_query_pair(pair);
      if (decode_uri_component(raw_k) == param_name_) {
        found = decode_uri_component(raw_val);
        break;
      }
    }
    v = std::move(found);
  }
}

void QueryParamsStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  if (values.empty()) {
    return;
  }

  std::vector<std::vector<std::string>> collected(param_to_key_.size());
  for (const auto &v : values) {
    if (v.empty()) {
      continue;
    }
    const std::string raw_q = extract_raw_query(v);
    absl::flat_hash_map<std::string, std::string> parsed;
    if (!raw_q.empty()) {
      for (std::string_view pair :
           absl::StrSplit(raw_q, '&', absl::SkipEmpty())) {
        const auto [raw_k, raw_val] = split_query_pair(pair);
        parsed.try_emplace(decode_uri_component(raw_k),
                           decode_uri_component(raw_val));
      }
    }

    for (size_t i = 0; i < param_to_key_.size(); ++i) {
      const auto it = parsed.find(param_to_key_[i].first);
      if (it != parsed.end()) {
        collected[i].push_back(it->second);
      } else if (!default_val_.empty()) {
        collected[i].push_back(default_val_);
      }
    }
  }

  for (size_t i = 0; i < param_to_key_.size(); ++i) {
    const auto &items = collected[i];
    if (items.empty()) {
      continue;
    }
    const std::string &target_key = param_to_key_[i].second;
    if (items.size() == 1) {
      insert_into_json(dict, target_key, jsoncons::json(items[0]), opts_);
    } else {
      jsoncons::json arr = jsoncons::json::array();
      for (const auto &item : items) {
        arr.push_back(item);
      }
      insert_into_json(dict, target_key, std::move(arr), opts_);
    }
  }

  values.clear();
}

void StripQueryStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &) {
  for (auto &v : values) {
    auto filter_query = [&](std::string_view raw_q) -> std::string {
      if (keep_params_.empty() && drop_params_.empty()) {
        return {};
      }
      std::vector<std::string_view> kept;
      for (std::string_view pair :
           absl::StrSplit(raw_q, '&', absl::SkipEmpty())) {
        const auto [raw_k, raw_val] = split_query_pair(pair);
        (void)raw_val;
        const std::string key = decode_uri_component(raw_k);
        const bool keep_ok =
            keep_params_.empty() || matches_any_glob(keep_params_, key);
        const bool drop_hit =
            !drop_params_.empty() && matches_any_glob(drop_params_, key);
        if (keep_ok && !drop_hit) {
          kept.push_back(pair);
        }
      }
      return kept.empty() ? std::string{} : absl::StrJoin(kept, "&");
    };

    auto uri = xsel::common::parse_uri(v);
    if (!uri) {
      continue;
    }

    const std::string joined =
        uri->query.empty() ? std::string{} : filter_query(uri->query);
    uri->query = joined;
    uri->has_query = !joined.empty();
    v = xsel::common::save_uri(*uri);
  }
}

FilterUrlsStep::FilterUrlsStep(std::vector<std::string> allowed_domains,
                               std::vector<std::string> blocked_domains,
                               std::vector<std::string> allowed_schemes,
                               std::string_view same_origin_of) {
  allowed_domains_.reserve(allowed_domains.size());
  for (const auto &d : allowed_domains) {
    allowed_domains_.push_back(absl::AsciiStrToLower(d));
  }
  blocked_domains_.reserve(blocked_domains.size());
  for (const auto &d : blocked_domains) {
    blocked_domains_.push_back(absl::AsciiStrToLower(d));
  }
  for (const auto &s : allowed_schemes) {
    allowed_schemes_.insert(absl::AsciiStrToLower(s));
  }
  if (!same_origin_of.empty()) {
    const ParsedOrigin origin = parse_url_origin(same_origin_of);
    if (!origin.valid || origin.host.empty()) {
      throw std::invalid_argument(
          "filter_urls: invalid same_origin_of URL: " +
          std::string(same_origin_of));
    }
    same_origin_scheme_ = origin.scheme;
    same_origin_host_ = origin.host;
    same_origin_port_ = origin.port;
    check_same_origin_ = true;
  }
}

void FilterUrlsStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &) {
  std::vector<std::string> kept;
  kept.reserve(values.size());
  for (auto &v : values) {
    if (v.empty()) {
      continue;
    }
    const ParsedOrigin parsed = parse_url_origin(v);
    if (!parsed.valid) {
      continue;
    }
    if (!allowed_schemes_.empty() &&
        (parsed.scheme.empty() || !allowed_schemes_.contains(parsed.scheme))) {
      continue;
    }
    if (check_same_origin_ &&
        (parsed.scheme != same_origin_scheme_ ||
         parsed.host != same_origin_host_ ||
         parsed.port != same_origin_port_)) {
      continue;
    }
    if (!allowed_domains_.empty() &&
        !any_domain_matches(allowed_domains_, parsed.host)) {
      continue;
    }
    if (any_domain_matches(blocked_domains_, parsed.host)) {
      continue;
    }
    kept.push_back(std::move(v));
  }
  values = std::move(kept);
}

void SlugifyStep::apply(Node, std::vector<std::string> &values,
                        jsoncons::json &) {
  for (auto &v : values) {
    const std::string lower = absl::AsciiStrToLower(v);
    std::string out;
    out.reserve(lower.size());
    bool prev_sep = true; // suppresses leading separator

    for (unsigned char ch : lower) {
      if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
        out.push_back(static_cast<char>(ch));
        prev_sep = false;
      } else if (!prev_sep && !separator_.empty()) {
        out.append(separator_);
        prev_sep = true;
      }
    }

    // Trim trailing separator if present.
    trim_trailing_separator(out, separator_);

    if (max_len_.has_value() && out.size() > *max_len_) {
      out.resize(*max_len_);
      trim_trailing_separator(out, separator_);
    }

    v = std::move(out);
  }
}

namespace {

bool is_unreserved_uri_char(unsigned char ch) noexcept {
  return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
         (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' ||
         ch == '~';
}

std::string encode_uri_component(std::string_view input, bool space_as_plus) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(input.size());
  for (unsigned char ch : input) {
    if (is_unreserved_uri_char(ch)) {
      out.push_back(static_cast<char>(ch));
    } else if (space_as_plus && ch == ' ') {
      out.push_back('+');
    } else {
      out.push_back('%');
      out.push_back(kHex[(ch >> 4) & 0x0F]);
      out.push_back(kHex[ch & 0x0F]);
    }
  }
  return out;
}

std::string update_query_params_in_uri(
    std::string_view uri_str,
    const std::vector<std::pair<std::string, std::string>> &updates) {
  auto uri = xsel::common::parse_uri(uri_str);
  if (!uri) {
    return std::string(uri_str);
  }

  std::vector<std::pair<std::string, std::string>> pairs;
  if (!uri->query.empty()) {
    for (std::string_view raw_pair :
         absl::StrSplit(uri->query, '&', absl::SkipEmpty())) {
      const auto [raw_k, raw_v] = split_query_pair(raw_pair);
      pairs.emplace_back(decode_uri_component(raw_k),
                         decode_uri_component(raw_v));
    }
  }

  for (const auto &[k, v] : updates) {
    bool replaced = false;
    for (auto it = pairs.begin(); it != pairs.end();) {
      if (it->first == k) {
        if (!replaced) {
          it->second = v;
          replaced = true;
          ++it;
        } else {
          it = pairs.erase(it);
        }
      } else {
        ++it;
      }
    }
    if (!replaced) {
      pairs.emplace_back(k, v);
    }
  }

  std::vector<std::string> encoded_pairs;
  encoded_pairs.reserve(pairs.size());
  for (const auto &[k, v] : pairs) {
    encoded_pairs.push_back(encode_uri_component(k, false) + "=" +
                            encode_uri_component(v, false));
  }
  uri->query = absl::StrJoin(encoded_pairs, "&");
  uri->has_query = !uri->query.empty();
  return xsel::common::save_uri(*uri);
}

} // namespace

void UrlDecodeStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  for (auto &v : values) {
    v = xsel::common::percent_decode(v, plus_as_space_);
  }
}

void UrlEncodeStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  for (auto &v : values) {
    v = encode_uri_component(v, space_as_plus_);
  }
}

void SetQueryParamStep::apply(Node, std::vector<std::string> &values,
                              jsoncons::json &) {
  const std::vector<std::pair<std::string, std::string>> updates = {
      {name_, value_}};
  for (auto &v : values) {
    v = update_query_params_in_uri(v, updates);
  }
}

void MergeQueryParamsStep::apply(Node, std::vector<std::string> &values,
                                 jsoncons::json &) {
  if (params_.empty()) {
    return;
  }
  for (auto &v : values) {
    v = update_query_params_in_uri(v, params_);
  }
}

void NormalizeUrlStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  for (auto &v : values) {
    auto uri = xsel::common::parse_uri(v);
    if (!uri) {
      continue;
    }
    uri->scheme = absl::AsciiStrToLower(uri->scheme);
    uri->host = absl::AsciiStrToLower(uri->host);
    if (strip_default_port_ && !uri->port.empty()) {
      struct DefaultPort {
        std::string_view scheme;
        std::string_view port;
      };
      static constexpr DefaultPort kDefaultPorts[] = {
          {"http", "80"},   {"https", "443"}, {"ws", "80"},
          {"wss", "443"},   {"ftp", "21"},
      };
      for (const auto &entry : kDefaultPorts) {
        if (uri->scheme == entry.scheme && uri->port == entry.port) {
          uri->port.clear();
          break;
        }
      }
    }
    if (!uri->path.empty()) {
      uri->path = xsel::common::detail::remove_dot_segments(uri->path);
    } else if (uri->has_authority) {
      uri->path = "/";
    }
    if (sort_query_ && !uri->query.empty()) {
      std::vector<std::string> parts;
      for (std::string_view p :
           absl::StrSplit(uri->query, '&', absl::SkipEmpty())) {
        parts.emplace_back(p);
      }
      std::sort(parts.begin(), parts.end());
      uri->query = absl::StrJoin(parts, "&");
    }
    if (strip_fragment_) {
      uri->fragment.clear();
      uri->has_fragment = false;
    }
    v = xsel::common::save_uri(*uri);
  }
}

} // namespace scraper
