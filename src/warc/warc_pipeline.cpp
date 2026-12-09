#include "common/uri_utils.hpp"
#include "warc/warc_pipeline.hpp"

#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/str_split.h>
#include <algorithm>
#include <charconv>
#include <optional>
#include <stdexcept>

namespace xsel::warc {

namespace {

int parse_int_strict(std::string_view sv, std::string_view context) {
  int val = 0;
  const auto [ptr, ec] =
      std::from_chars(sv.data(), sv.data() + sv.size(), val);
  if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
    throw std::runtime_error("Invalid " + std::string(context) + ": " +
                             std::string(sv));
  }
  return val;
}

jsoncons::json make_warc_base_envelope(const WarcRecord &rec) {
  jsoncons::json env = jsoncons::json::object();
  env.insert_or_assign("url", rec.target_uri);
  env.insert_or_assign("date", rec.date);
  env.insert_or_assign("record_id", rec.record_id);
  env.insert_or_assign("warc_type", rec.warc_type);
  env.insert_or_assign("status", rec.http_status);
  env.insert_or_assign("content_type", rec.http_content_type);
  return env;
}

std::optional<std::string> normalize_filter_csv(std::string_view csv) {
  std::string trimmed =
      absl::AsciiStrToLower(absl::StripAsciiWhitespace(csv));
  if (trimmed.empty() || trimmed == "all" || trimmed == "*") {
    return std::nullopt;
  }
  return trimmed;
}

} // namespace

std::vector<std::string> parse_csv_filter(std::string_view csv) {
  const auto trimmed = normalize_filter_csv(csv);
  if (!trimmed.has_value()) {
    return {};
  }
  std::vector<std::string> out;
  for (std::string_view part : absl::StrSplit(*trimmed, ',')) {
    const std::string_view clean = absl::StripAsciiWhitespace(part);
    if (!clean.empty()) {
      out.emplace_back(clean);
    }
  }
  return out;
}

std::vector<std::pair<int, int>> parse_status_filter(std::string_view csv) {
  const auto trimmed = normalize_filter_csv(csv);
  if (!trimmed.has_value()) {
    return {};
  }

  std::vector<std::pair<int, int>> out;
  for (std::string_view tok : absl::StrSplit(*trimmed, ',')) {
    tok = absl::StripAsciiWhitespace(tok);
    if (tok.empty()) {
      continue;
    }
    if (tok.size() == 3 && tok[1] == 'x' && tok[2] == 'x' &&
        tok[0] >= '1' && tok[0] <= '5') {
      const int base = (tok[0] - '0') * 100;
      out.emplace_back(base, base + 99);
      continue;
    }
    const size_t dash = tok.find('-');
    if (dash != std::string_view::npos) {
      const int lo = parse_int_strict(
          absl::StripAsciiWhitespace(tok.substr(0, dash)), "HTTP status");
      const int hi = parse_int_strict(
          absl::StripAsciiWhitespace(tok.substr(dash + 1)), "HTTP status");
      if (lo > hi) {
        throw std::runtime_error("Invalid HTTP status range: " +
                                 std::string(tok));
      }
      out.emplace_back(lo, hi);
      continue;
    }
    const int code = parse_int_strict(tok, "HTTP status");
    out.emplace_back(code, code);
  }
  return out;
}

std::string extract_uri_host(std::string_view uri) {
  const auto parsed = xsel::common::parse_uri(uri);
  if (!parsed.has_value() || parsed->scheme.empty() || parsed->host.empty()) {
    return {};
  }
  std::string_view host = parsed->host;
  if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
    host = host.substr(1, host.size() - 2);
  }
  return absl::AsciiStrToLower(host);
}

bool matches_warc_filter(const WarcRecord &rec, const WarcFilter &filter) {
  if (!filter.warc_types.empty()) {
    const bool type_ok = std::any_of(
        filter.warc_types.begin(), filter.warc_types.end(),
        [&](const std::string &t) { return rec.warc_type == t; });
    if (!type_ok) {
      return false;
    }
  }

  if (!filter.status_ranges.empty() && rec.http_status > 0) {
    const bool status_ok = std::any_of(
        filter.status_ranges.begin(), filter.status_ranges.end(),
        [&](const std::pair<int, int> &r) {
          return rec.http_status >= r.first && rec.http_status <= r.second;
        });
    if (!status_ok) {
      return false;
    }
  }

  if (!filter.content_types.empty()) {
    const bool mime_ok = std::any_of(
        filter.content_types.begin(), filter.content_types.end(),
        [&](const std::string &m) { return rec.http_content_type == m; });
    if (!mime_ok) {
      return false;
    }
  }

  if (!filter.url_prefix.empty() &&
      !absl::StartsWith(rec.target_uri, filter.url_prefix)) {
    return false;
  }

  if (!filter.host.empty() &&
      extract_uri_host(rec.target_uri) !=
          absl::AsciiStrToLower(filter.host)) {
    return false;
  }

  return true;
}

jsoncons::json make_warc_envelope(const WarcRecord &rec,
                                  jsoncons::json result) {
  jsoncons::json env = make_warc_base_envelope(rec);
  env.insert_or_assign("result", std::move(result));
  return env;
}

jsoncons::json make_warc_error_envelope(const WarcRecord &rec,
                                        std::string error) {
  jsoncons::json env = make_warc_base_envelope(rec);
  env.insert_or_assign("error", std::move(error));
  return env;
}

} // namespace xsel::warc
