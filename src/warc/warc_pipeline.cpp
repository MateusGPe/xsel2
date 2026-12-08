#include "warc/warc_pipeline.hpp"

#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/str_split.h>
#include <algorithm>
#include <charconv>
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

} // namespace

std::vector<std::string> parse_csv_filter(std::string_view csv) {
  const std::string trimmed = absl::AsciiStrToLower(absl::StripAsciiWhitespace(csv));
  if (trimmed.empty() || trimmed == "all" || trimmed == "*") {
    return {};
  }
  std::vector<std::string> out;
  for (std::string_view part : absl::StrSplit(trimmed, ',')) {
    const std::string_view clean = absl::StripAsciiWhitespace(part);
    if (!clean.empty()) {
      out.emplace_back(clean);
    }
  }
  return out;
}

std::vector<std::pair<int, int>> parse_status_filter(std::string_view csv) {
  const std::string trimmed = absl::AsciiStrToLower(absl::StripAsciiWhitespace(csv));
  if (trimmed.empty() || trimmed == "all" || trimmed == "*") {
    return {};
  }

  std::vector<std::pair<int, int>> out;
  for (std::string_view tok : absl::StrSplit(trimmed, ',')) {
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
  const size_t scheme_sep = uri.find("://");
  if (scheme_sep == std::string_view::npos) {
    return {};
  }
  std::string_view rest = uri.substr(scheme_sep + 3);
  const size_t path_pos = rest.find_first_of("/?#");
  if (path_pos != std::string_view::npos) {
    rest = rest.substr(0, path_pos);
  }
  const size_t at_pos = rest.rfind('@');
  if (at_pos != std::string_view::npos) {
    rest = rest.substr(at_pos + 1);
  }
  if (!rest.empty() && rest.front() == '[') {
    const size_t close_bracket = rest.find(']');
    if (close_bracket != std::string_view::npos) {
      return absl::AsciiStrToLower(rest.substr(1, close_bracket - 1));
    }
  }
  const size_t colon = rest.find(':');
  if (colon != std::string_view::npos) {
    rest = rest.substr(0, colon);
  }
  return absl::AsciiStrToLower(rest);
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
