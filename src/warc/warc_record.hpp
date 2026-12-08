#pragma once

#include "warc/http_payload.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace xsel::warc {

/// Resource limits to guard against malformed headers, huge payloads, or bombs.
struct WarcLimits {
  size_t max_header_bytes = 1024 * 1024;       // 1 MiB
  size_t max_record_bytes = 64 * 1024 * 1024;  // 64 MiB (0 = unlimited)
};

/// Single parsed WARC record with optional extracted HTTP response fields.
struct WarcRecord {
  std::string warc_version;
  std::string warc_type;
  std::string record_id;
  std::string target_uri;
  std::string date;
  std::string warc_content_type;
  uint64_t content_length = 0;
  HeaderMap warc_headers;

  // Extracted HTTP fields (for response records) or direct payload (for resource).
  int http_status = 0;
  std::string http_reason;
  std::string http_content_type; // normalized lowercase MIME type
  std::string http_charset;
  HeaderMap http_headers;
  std::string body;
};

/// Filter criteria for selecting WARC records to process.
struct WarcFilter {
  std::vector<std::string> warc_types = {"response", "resource"};
  std::vector<std::pair<int, int>> status_ranges = {{200, 299}};
  std::vector<std::string> content_types = {
      "text/html", "application/xhtml+xml", "application/xml", "text/xml"};
  std::string url_prefix;
  std::string host;
  size_t max_records = 0; // 0 = unlimited
  bool strict = false;
};

} // namespace xsel::warc
