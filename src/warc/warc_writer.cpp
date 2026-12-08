#include "warc/warc_writer.hpp"
#include "warc/zlib_stream.hpp"

#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <array>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <jsoncons/json.hpp>
#include <random>
#include <stdexcept>

namespace xsel::warc {

namespace {

std::string generate_uuid_urn() {
  std::random_device rd;
  std::mt19937_64 rng(rd());
  std::array<uint8_t, 16> bytes{};
  for (size_t i = 0; i < 16; i += 8) {
    uint64_t v = rng();
    for (size_t j = 0; j < 8; ++j) {
      bytes[i + j] = static_cast<uint8_t>((v >> (j * 8)) & 0xFFU);
    }
  }
  bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0FU) | 0x40U);
  bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3FU) | 0x80U);

  char buf[64];
  std::snprintf(
      buf, sizeof(buf),
      "<urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%"
      "02x%02x>",
      bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6],
      bytes[7], bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13],
      bytes[14], bytes[15]);
  return std::string(buf);
}

std::string current_utc_iso8601() {
  const std::time_t now = std::time(nullptr);
  std::tm tm_utc{};
#if defined(_WIN32)
  gmtime_s(&tm_utc, &now);
#else
  gmtime_r(&now, &tm_utc);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
  return std::string(buf);
}

std::string default_http_reason(int status) {
  switch (status) {
  case 200:
    return "OK";
  case 201:
    return "Created";
  case 204:
    return "No Content";
  case 301:
    return "Moved Permanently";
  case 302:
    return "Found";
  case 304:
    return "Not Modified";
  case 400:
    return "Bad Request";
  case 403:
    return "Forbidden";
  case 404:
    return "Not Found";
  case 500:
    return "Internal Server Error";
  default:
    return "OK";
  }
}

std::string infer_mime_type(const std::filesystem::path &p) {
  const std::string ext = absl::AsciiStrToLower(p.extension().string());
  if (ext == ".html" || ext == ".htm")
    return "text/html; charset=utf-8";
  if (ext == ".xhtml")
    return "application/xhtml+xml; charset=utf-8";
  if (ext == ".xml")
    return "application/xml; charset=utf-8";
  if (ext == ".json")
    return "application/json; charset=utf-8";
  if (ext == ".js" || ext == ".mjs")
    return "application/javascript; charset=utf-8";
  if (ext == ".css")
    return "text/css; charset=utf-8";
  if (ext == ".txt" || ext == ".md")
    return "text/plain; charset=utf-8";
  if (ext == ".svg")
    return "image/svg+xml";
  if (ext == ".png")
    return "image/png";
  if (ext == ".jpg" || ext == ".jpeg")
    return "image/jpeg";
  return "application/octet-stream";
}

std::unique_ptr<StreamCompressor> make_compressor(bool gzip) {
  if (gzip) {
    return std::make_unique<GzipCompressor>();
  }
  return std::make_unique<NullCompressor>();
}

std::string read_file_bytes(const std::filesystem::path &p) {
  std::ifstream ifs(p, std::ios::binary);
  if (!ifs.is_open()) {
    throw std::runtime_error("Cannot open input file for WARC packing: " +
                             p.string());
  }
  std::string data;
  ifs.seekg(0, std::ios::end);
  const auto sz = ifs.tellg();
  if (sz > 0) {
    data.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    ifs.read(data.data(), sz);
  }
  return data;
}

std::string join_base_url(std::string_view base_url,
                          std::string_view rel_path) {
  std::string out(base_url);
  if (out.empty()) {
    out = "file://";
  }
  if (out.back() != '/' && (rel_path.empty() || rel_path.front() != '/')) {
    out.push_back('/');
  } else if (out.back() == '/' && !rel_path.empty() &&
             rel_path.front() == '/') {
    rel_path.remove_prefix(1);
  }
  out.append(rel_path);
  return out;
}

} // namespace

WarcWriter::WarcWriter(std::unique_ptr<ByteSink> sink,
                       std::unique_ptr<StreamCompressor> compressor,
                       WarcWriterOptions opts)
    : sink_(std::move(sink)), compressor_(std::move(compressor)),
      opts_(std::move(opts)) {
  if (!sink_) {
    throw std::invalid_argument("WarcWriter requires a non-null ByteSink");
  }
  if (!compressor_) {
    compressor_ = make_compressor(opts_.gzip);
  }
}

WarcWriter::~WarcWriter() {
  if (!closed_) {
    try {
      close();
    } catch (...) {
    }
  }
}

std::unique_ptr<WarcWriter> WarcWriter::to_file(const std::string &path,
                                                WarcWriterOptions opts) {
  if (absl::EndsWithIgnoreCase(path, ".gz")) {
    opts.gzip = true;
  }
  return std::make_unique<WarcWriter>(
      std::make_unique<FileByteSink>(path), make_compressor(opts.gzip),
      std::move(opts));
}

std::unique_ptr<WarcWriter> WarcWriter::to_stream(std::ostream &out,
                                                  WarcWriterOptions opts) {
  return std::make_unique<WarcWriter>(
      std::make_unique<OstreamByteSink>(out), make_compressor(opts.gzip),
      std::move(opts));
}

void WarcWriter::ensure_warcinfo_written() {
  if (warcinfo_written_ || !opts_.write_warcinfo) {
    return;
  }
  warcinfo_written_ = true;

  WarcRecord info;
  info.warc_version = opts_.warc_version;
  info.warc_type = "warcinfo";
  info.record_id = generate_uuid_urn();
  info.date = current_utc_iso8601();
  info.warc_content_type = "application/warc-fields";
  info.body = "software: " + opts_.software + "\r\nformat: WARC File Format 1.1\r\n";
  write_record(std::move(info));
}

void WarcWriter::emit_raw_record(std::string_view serialized) {
  std::string out_buf;
  compressor_->compress_record(serialized, out_buf);
  if (!out_buf.empty()) {
    sink_->write(out_buf.data(), out_buf.size());
  }
}

void WarcWriter::write_record(WarcRecord rec) {
  if (closed_) {
    throw std::runtime_error("Cannot write to closed WarcWriter");
  }
  if (rec.warc_type != "warcinfo") {
    ensure_warcinfo_written();
  } else {
    warcinfo_written_ = true;
  }

  if (rec.warc_version.empty()) {
    rec.warc_version = opts_.warc_version;
  }
  if (rec.warc_type.empty()) {
    rec.warc_type = "resource";
  }
  if (rec.record_id.empty()) {
    rec.record_id = generate_uuid_urn();
  }
  if (rec.date.empty()) {
    rec.date = current_utc_iso8601();
  }
  if (rec.warc_content_type.empty()) {
    rec.warc_content_type = "application/octet-stream";
  }

  std::string serialized;
  serialized.reserve(256 + rec.body.size());
  serialized += rec.warc_version + "\r\n";
  serialized += "WARC-Type: " + rec.warc_type + "\r\n";
  serialized += "WARC-Record-ID: " + rec.record_id + "\r\n";
  serialized += "WARC-Date: " + rec.date + "\r\n";
  if (!rec.target_uri.empty()) {
    serialized += "WARC-Target-URI: " + rec.target_uri + "\r\n";
  }
  serialized += "Content-Type: " + rec.warc_content_type + "\r\n";
  serialized += "Content-Length: " + std::to_string(rec.body.size()) + "\r\n";

  for (const auto &[k, v] : rec.warc_headers) {
    const std::string lk = absl::AsciiStrToLower(k);
    if (lk == "warc-type" || lk == "warc-record-id" || lk == "warc-date" ||
        lk == "warc-target-uri" || lk == "content-type" ||
        lk == "content-length") {
      continue;
    }
    serialized += k + ": " + v + "\r\n";
  }

  serialized += "\r\n";
  serialized += rec.body;
  serialized += "\r\n\r\n";

  emit_raw_record(serialized);
}

void WarcWriter::write_resource(std::string_view target_uri,
                                std::string_view content_type,
                                std::string_view payload,
                                std::string_view date) {
  WarcRecord rec;
  rec.warc_type = "resource";
  rec.target_uri = std::string(target_uri);
  rec.warc_content_type = std::string(content_type);
  rec.date = std::string(date);
  rec.body.assign(payload.data(), payload.size());
  write_record(std::move(rec));
}

void WarcWriter::write_response(std::string_view target_uri, int status,
                                std::string_view reason,
                                const HeaderMap &http_headers,
                                std::string_view body,
                                std::string_view date) {
  const std::string effective_reason =
      reason.empty() ? default_http_reason(status) : std::string(reason);

  std::string http_payload;
  http_payload.reserve(128 + body.size());
  http_payload += "HTTP/1.1 " + std::to_string(status) + " " +
                  effective_reason + "\r\n";
  bool has_content_length = false;
  for (const auto &[k, v] : http_headers) {
    if (absl::EqualsIgnoreCase(k, "content-length")) {
      has_content_length = true;
    }
    http_payload += k + ": " + v + "\r\n";
  }
  if (!has_content_length) {
    http_payload += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  }
  http_payload += "\r\n";
  http_payload.append(body.data(), body.size());

  WarcRecord rec;
  rec.warc_type = "response";
  rec.target_uri = std::string(target_uri);
  rec.warc_content_type = "application/http; msgtype=response";
  rec.date = std::string(date);
  rec.body = std::move(http_payload);
  write_record(std::move(rec));
}

void WarcWriter::flush() {
  if (!closed_ && sink_) {
    sink_->flush();
  }
}

void WarcWriter::close() {
  if (!closed_ && sink_) {
    sink_->close();
    closed_ = true;
  }
}

void pack_paths_to_warc(WarcWriter &writer,
                        const std::vector<std::string> &paths,
                        std::string_view base_url, bool recursive) {
  namespace fs = std::filesystem;
  for (const std::string &raw_path : paths) {
    const fs::path p(raw_path);
    if (!fs::exists(p)) {
      throw std::runtime_error("Pack input path does not exist: " + raw_path);
    }
    if (fs::is_regular_file(p)) {
      const std::string uri =
          join_base_url(base_url, p.filename().generic_string());
      writer.write_resource(uri, infer_mime_type(p), read_file_bytes(p));
      continue;
    }
    if (fs::is_directory(p)) {
      auto emit_entry = [&](const fs::directory_entry &entry) {
        if (!entry.is_regular_file()) {
          return;
        }
        const fs::path rel = fs::relative(entry.path(), p);
        const std::string uri = join_base_url(base_url, rel.generic_string());
        writer.write_resource(uri, infer_mime_type(entry.path()),
                              read_file_bytes(entry.path()));
      };
      if (recursive) {
        for (const auto &entry : fs::recursive_directory_iterator(p)) {
          emit_entry(entry);
        }
      } else {
        for (const auto &entry : fs::directory_iterator(p)) {
          emit_entry(entry);
        }
      }
    }
  }
}

void pack_ndjson_to_warc(WarcWriter &writer, std::istream &in) {
  std::string line;
  while (std::getline(in, line)) {
    if (absl::StripAsciiWhitespace(line).empty()) {
      continue;
    }
    const jsoncons::json obj = jsoncons::json::parse(line);
    const std::string url = obj.get_value_or<std::string>("url", "");
    const int status = obj.get_value_or<int>("status", 200);
    const std::string reason = obj.get_value_or<std::string>("reason", "");
    const std::string body = obj.get_value_or<std::string>("body", "");
    const std::string date = obj.get_value_or<std::string>("date", "");

    HeaderMap hdrs;
    if (obj.contains("headers") && obj["headers"].is_object()) {
      for (const auto &kv : obj["headers"].object_range()) {
        hdrs.insert_or_assign(kv.key(), kv.value().as<std::string>());
      }
    }
    writer.write_response(url, status, reason, hdrs, body, date);
  }
}

} // namespace xsel::warc
