#include "warc/warc_reader.hpp"
#include "warc/http_payload.hpp"

#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace xsel::warc {

namespace {

bool has_zip_magic(std::string_view prefix) {
  return prefix.size() >= 4 && prefix[0] == 'P' && prefix[1] == 'K' &&
         prefix[2] == '\x03' && prefix[3] == '\x04';
}

class PrependByteSource final : public ByteSource {
public:
  PrependByteSource(std::string prefix, std::unique_ptr<ByteSource> tail)
      : prefix_(std::move(prefix)), tail_(std::move(tail)) {}

  size_t read(char *dst, size_t max_bytes) override {
    if (pos_ < prefix_.size()) {
      const size_t n = std::min(max_bytes, prefix_.size() - pos_);
      std::memcpy(dst, prefix_.data() + pos_, n);
      pos_ += n;
      return n;
    }
    return tail_ ? tail_->read(dst, max_bytes) : 0;
  }

  [[nodiscard]] bool eof() const override {
    return pos_ >= prefix_.size() && (!tail_ || tail_->eof());
  }

private:
  std::string prefix_;
  size_t pos_ = 0;
  std::unique_ptr<ByteSource> tail_;
};

std::unique_ptr<ByteSourceSequence>
wrap_source_or_wacz(std::unique_ptr<ByteSource> source) {
  if (!source) {
    throw std::invalid_argument("WarcReader requires a non-null ByteSource");
  }
  char hdr[4];
  size_t got = 0;
  while (got < sizeof(hdr)) {
    const size_t n = source->read(hdr + got, sizeof(hdr) - got);
    if (n == 0) {
      break;
    }
    got += n;
  }
  std::string prefix(hdr, got);
  if (has_zip_magic(prefix)) {
    std::string all = std::move(prefix);
    char buf[65536];
    while (true) {
      const size_t n = source->read(buf, sizeof(buf));
      if (n == 0) {
        break;
      }
      all.append(buf, n);
    }
    return WaczArchive::from_memory(std::move(all));
  }
  return std::make_unique<SingleByteSourceSequence>(
      std::make_unique<PrependByteSource>(std::move(prefix),
                                          std::move(source)));
}

} // namespace

WarcReader::WarcReader(std::unique_ptr<ByteSource> source, WarcLimits limits)
    : WarcReader(wrap_source_or_wacz(std::move(source)), limits) {}

WarcReader::WarcReader(std::unique_ptr<ByteSourceSequence> sequence,
                       WarcLimits limits)
    : sequence_(std::move(sequence)), limits_(limits) {
  if (!sequence_) {
    throw std::invalid_argument(
        "WarcReader requires a non-null ByteSourceSequence");
  }
  advance_stream();
}

std::unique_ptr<WarcReader> WarcReader::from_file(const std::string &path,
                                                  WarcLimits limits) {
  // Peek first 4 bytes to stream .wacz directly from disk without buffering.
  {
    std::ifstream probe(path, std::ios::binary);
    if (probe.is_open()) {
      char hdr[4];
      probe.read(hdr, sizeof(hdr));
      if (probe.gcount() == 4 &&
          has_zip_magic(std::string_view(hdr, 4))) {
        return std::make_unique<WarcReader>(WaczArchive::from_file(path),
                                            limits);
      }
    }
  }
  return std::make_unique<WarcReader>(
      std::make_unique<SingleByteSourceSequence>(
          std::make_unique<FileByteSource>(path)),
      limits);
}

bool WarcReader::advance_stream() {
  auto next_src = sequence_->next_source();
  if (!next_src) {
    stream_.reset();
    return false;
  }
  const size_t buf_cap =
      limits_.max_record_bytes > 0
          ? (limits_.max_record_bytes + limits_.max_header_bytes + 65536)
          : 0;
  stream_ = std::make_unique<BufferedStream>(std::move(next_src), buf_cap);
  return true;
}

std::optional<WaczMetadata> WarcReader::wacz_metadata() const {
  return sequence_ ? sequence_->wacz_metadata() : std::nullopt;
}

bool WarcReader::next(WarcRecord &out, std::string &error_out) {
  out = WarcRecord{};
  error_out.clear();

  try {
    std::string line;
    size_t header_bytes = 0;

    // Skip blank lines between records until version line or clean EOF.
    while (true) {
      if (!stream_) {
        return false;
      }
      if (!stream_->read_line(line, limits_.max_header_bytes)) {
        if (!advance_stream()) {
          return false;
        }
        continue;
      }
      if (!line.empty()) {
        break;
      }
    }

    const std::string_view trimmed_ver = absl::StripAsciiWhitespace(line);
    if (!absl::StartsWith(trimmed_ver, "WARC/")) {
      error_out = "Expected WARC version header, got: " + line;
      return false;
    }
    const std::string_view ver_num = trimmed_ver.substr(5);
    const size_t dot = ver_num.find('.');
    auto all_digits = [](std::string_view s) {
      return !s.empty() &&
             std::all_of(s.begin(), s.end(),
                         [](unsigned char c) { return std::isdigit(c) != 0; });
    };
    if (dot == std::string_view::npos || !all_digits(ver_num.substr(0, dot)) ||
        !all_digits(ver_num.substr(dot + 1))) {
      error_out = "Malformed WARC version header: " + line;
      return false;
    }
    out.warc_version = std::string(trimmed_ver);
    header_bytes += line.size() + 2;

    bool has_content_length = false;
    bool header_terminated = false;
    while (stream_->read_line(line, limits_.max_header_bytes)) {
      if (line.empty()) {
        header_terminated = true;
        break;
      }
      header_bytes += line.size() + 2;
      if (limits_.max_header_bytes > 0 &&
          header_bytes > limits_.max_header_bytes) {
        error_out = "WARC header block exceeds max_header_bytes";
        return false;
      }

      const size_t colon = line.find(':');
      if (colon == std::string::npos || colon == 0) {
        error_out = "Malformed WARC header line (missing ':'): " + line;
        return false;
      }
      std::string key =
          absl::AsciiStrToLower(absl::StripAsciiWhitespace(
              std::string_view(line).substr(0, colon)));
      std::string val(
          absl::StripAsciiWhitespace(std::string_view(line).substr(colon + 1)));

      if (key == "warc-type") {
        out.warc_type = absl::AsciiStrToLower(val);
      } else if (key == "warc-record-id") {
        out.record_id = val;
      } else if (key == "warc-target-uri") {
        out.target_uri = val;
      } else if (key == "warc-date") {
        out.date = val;
      } else if (key == "content-type") {
        out.warc_content_type = val;
      } else if (key == "content-length") {
        uint64_t len = 0;
        const auto [ptr, ec] =
            std::from_chars(val.data(), val.data() + val.size(), len);
        if (ec != std::errc{} || ptr != val.data() + val.size()) {
          error_out = "Invalid WARC Content-Length: " + val;
          return false;
        }
        out.content_length = len;
        has_content_length = true;
      }
      out.warc_headers.insert_or_assign(std::move(key), std::move(val));
    }

    if (!header_terminated) {
      error_out = "Unexpected EOF in WARC header block";
      return false;
    }

    if (!has_content_length) {
      error_out = "Missing Content-Length in WARC record";
      return false;
    }

    if (out.content_length > std::numeric_limits<size_t>::max()) {
      error_out = "WARC record Content-Length exceeds addressable memory";
      return false;
    }

    if (limits_.max_record_bytes > 0 &&
        out.content_length > limits_.max_record_bytes) {
      error_out = "WARC record Content-Length (" +
                  std::to_string(out.content_length) +
                  ") exceeds max_record_bytes (" +
                  std::to_string(limits_.max_record_bytes) + ")";
      return false;
    }

    std::string payload;
    if (out.content_length > 0 &&
        !stream_->read_exact(payload, static_cast<size_t>(out.content_length))) {
      error_out = "Unexpected EOF while reading WARC record payload";
      return false;
    }

    if (out.warc_type == "response" &&
        absl::StrContainsIgnoreCase(out.warc_content_type, "application/http")) {
      const size_t max_body =
          limits_.max_record_bytes > 0 ? limits_.max_record_bytes : 0;
      HttpResponse http = parse_http_response(payload, max_body);
      out.http_status = http.status;
      out.http_reason = std::move(http.reason);
      out.http_content_type = std::move(http.content_type);
      out.http_charset = std::move(http.charset);
      out.http_headers = std::move(http.headers);
      out.body = std::move(http.body);
    } else {
      parse_content_type_header(out.warc_content_type, out.http_content_type,
                                out.http_charset);
      out.body = std::move(payload);
    }

    return true;
  } catch (const std::exception &e) {
    error_out = e.what();
    return false;
  }
}

} // namespace xsel::warc
