#include "warc/http_payload.hpp"
#include "warc/zlib_stream.hpp"

#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/str_split.h>
#include <charconv>
#include <stdexcept>

namespace xsel::warc {

namespace {

std::string_view trim_sv(std::string_view sv) {
  return absl::StripAsciiWhitespace(sv);
}

std::string decode_chunked_body(std::string_view raw, size_t max_body_bytes) {
  std::string out;
  size_t pos = 0;

  while (pos < raw.size()) {
    size_t line_end = raw.find('\n', pos);
    if (line_end == std::string_view::npos) {
      break;
    }
    std::string_view size_line = raw.substr(pos, line_end - pos);
    if (!size_line.empty() && size_line.back() == '\r') {
      size_line.remove_suffix(1);
    }
    const size_t semi = size_line.find(';');
    if (semi != std::string_view::npos) {
      size_line = size_line.substr(0, semi);
    }
    size_line = trim_sv(size_line);
    if (size_line.empty()) {
      pos = line_end + 1;
      continue;
    }

    size_t chunk_size = 0;
    const auto [ptr, ec] = std::from_chars(
        size_line.data(), size_line.data() + size_line.size(), chunk_size, 16);
    if (ec != std::errc{} || ptr != size_line.data() + size_line.size()) {
      throw std::runtime_error("Invalid HTTP chunked size line");
    }

    pos = line_end + 1;
    if (chunk_size == 0) {
      break;
    }
    if (max_body_bytes > 0 &&
        (out.size() >= max_body_bytes ||
         chunk_size > max_body_bytes - out.size())) {
      throw std::runtime_error("Chunked HTTP body exceeds max_body_bytes");
    }
    if (chunk_size > raw.size() - pos) {
      out.append(raw.substr(pos));
      break;
    }
    out.append(raw.substr(pos, chunk_size));
    pos += chunk_size;

    if (pos < raw.size() && raw[pos] == '\r') {
      ++pos;
    }
    if (pos < raw.size() && raw[pos] == '\n') {
      ++pos;
    }
  }
  return out;
}

} // namespace

void parse_content_type_header(std::string_view value, std::string &mime_out,
                               std::string &charset_out) {
  mime_out.clear();
  charset_out.clear();

  const size_t semi = value.find(';');
  const std::string_view mime_part =
      trim_sv(semi == std::string_view::npos ? value : value.substr(0, semi));
  mime_out = absl::AsciiStrToLower(mime_part);

  if (semi == std::string_view::npos) {
    return;
  }
  for (std::string_view param : absl::StrSplit(value.substr(semi + 1), ';')) {
    param = trim_sv(param);
    const size_t eq = param.find('=');
    if (eq == std::string_view::npos) {
      continue;
    }
    const std::string key = absl::AsciiStrToLower(trim_sv(param.substr(0, eq)));
    if (key == "charset") {
      std::string_view val = trim_sv(param.substr(eq + 1));
      if (val.size() >= 2 &&
          ((val.front() == '"' && val.back() == '"') ||
           (val.front() == '\'' && val.back() == '\''))) {
        val = val.substr(1, val.size() - 2);
      }
      charset_out.assign(val);
      break;
    }
  }
}

HttpResponse parse_http_response(std::string_view raw, size_t max_body_bytes) {
  HttpResponse res;

  size_t sep_pos = raw.find("\r\n\r\n");
  size_t sep_len = 4;
  if (sep_pos == std::string_view::npos) {
    sep_pos = raw.find("\n\n");
    sep_len = 2;
  }

  if (sep_pos == std::string_view::npos) {
    res.body.assign(raw);
    return res;
  }

  const std::string_view header_block = raw.substr(0, sep_pos);
  std::string_view body_view = raw.substr(sep_pos + sep_len);

  bool first_line = true;
  for (std::string_view line : absl::StrSplit(header_block, '\n')) {
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    if (first_line) {
      first_line = false;
      // HTTP/1.1 200 OK
      const size_t sp1 = line.find(' ');
      if (sp1 != std::string_view::npos) {
        std::string_view rest = trim_sv(line.substr(sp1 + 1));
        const size_t sp2 = rest.find(' ');
        std::string_view code_sv =
            sp2 == std::string_view::npos ? rest : rest.substr(0, sp2);
        int code = 0;
        const auto [ptr, ec] = std::from_chars(
            code_sv.data(), code_sv.data() + code_sv.size(), code);
        if (ec == std::errc{} && ptr == code_sv.data() + code_sv.size()) {
          res.status = code;
        }
        if (sp2 != std::string_view::npos) {
          res.reason.assign(trim_sv(rest.substr(sp2 + 1)));
        }
      }
      continue;
    }

    const size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }
    std::string key = absl::AsciiStrToLower(trim_sv(line.substr(0, colon)));
    std::string val(trim_sv(line.substr(colon + 1)));
    res.headers.insert_or_assign(std::move(key), std::move(val));
  }

  if (auto it = res.headers.find("content-type"); it != res.headers.end()) {
    parse_content_type_header(it->second, res.content_type, res.charset);
  }

  std::string decoded_chunked;
  if (auto it = res.headers.find("transfer-encoding"); it != res.headers.end()) {
    if (absl::StrContainsIgnoreCase(it->second, "chunked")) {
      decoded_chunked = decode_chunked_body(body_view, max_body_bytes);
      body_view = decoded_chunked;
    }
  }

  if (auto it = res.headers.find("content-encoding"); it != res.headers.end()) {
    const std::string enc = absl::AsciiStrToLower(it->second);
    if (absl::StrContains(enc, "gzip")) {
      res.body = decompress_buffer(body_view, ZlibDecompressor::Mode::Gzip,
                                   max_body_bytes);
      return res;
    }
    if (absl::StrContains(enc, "deflate")) {
      res.body = decompress_buffer(
          body_view, ZlibDecompressor::Mode::AutoGzipZlib, max_body_bytes);
      return res;
    }
  }

  res.body.assign(body_view);
  return res;
}

} // namespace xsel::warc
