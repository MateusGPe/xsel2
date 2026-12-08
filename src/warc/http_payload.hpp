#pragma once

#include <absl/container/flat_hash_map.h>
#include <cstddef>
#include <string>
#include <string_view>

namespace xsel::warc {

using HeaderMap = absl::flat_hash_map<std::string, std::string>;

struct HttpResponse {
  int status = 0;
  std::string reason;
  std::string content_type; // normalized lowercase base MIME type
  std::string charset;
  HeaderMap headers; // lowercased header names
  std::string body;
};

/// Parses an HTTP/1.x response payload (headers + optional chunked/gzip body).
[[nodiscard]] HttpResponse
parse_http_response(std::string_view raw,
                    size_t max_body_bytes = 64 * 1024 * 1024);

/// Extracts normalized lowercase MIME type and optional charset from Content-Type.
void parse_content_type_header(std::string_view value, std::string &mime_out,
                               std::string &charset_out);

} // namespace xsel::warc
