#pragma once

#include "warc/byte_sink.hpp"
#include "warc/stream_codec.hpp"
#include "warc/warc_record.hpp"

#include <istream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xsel::warc {

struct WarcWriterOptions {
  bool gzip = false;
  std::string warc_version = "WARC/1.1";
  std::string software = "xsel2";
  bool write_warcinfo = true;
};

/// Streaming ISO 28500 WARC/1.0 and WARC/1.1 writer (.warc and multi-member
/// .warc.gz).
class WarcWriter {
public:
  WarcWriter(std::unique_ptr<ByteSink> sink,
             std::unique_ptr<StreamCompressor> compressor,
             WarcWriterOptions opts = {});
  ~WarcWriter();

  WarcWriter(const WarcWriter &) = delete;
  WarcWriter &operator=(const WarcWriter &) = delete;

  /// Opens a WARC file for writing; auto-enables gzip for .gz paths.
  static std::unique_ptr<WarcWriter> to_file(const std::string &path,
                                             WarcWriterOptions opts = {});

  /// Wraps an existing std::ostream for writing.
  static std::unique_ptr<WarcWriter> to_stream(std::ostream &out,
                                               WarcWriterOptions opts = {});

  /// Writes a complete WARC record (computes Content-Length, Record-ID, Date if
  /// empty).
  void write_record(WarcRecord rec);

  /// Convenience helper: writes a `resource` record.
  void write_resource(std::string_view target_uri,
                      std::string_view content_type, std::string_view payload,
                      std::string_view date = "");

  /// Convenience helper: writes an HTTP `response` record.
  void write_response(std::string_view target_uri, int status,
                      std::string_view reason, const HeaderMap &http_headers,
                      std::string_view body, std::string_view date = "");

  void flush();
  void close();

private:
  void ensure_warcinfo_written();
  void emit_raw_record(std::string_view serialized);

  std::unique_ptr<ByteSink> sink_;
  std::unique_ptr<StreamCompressor> compressor_;
  WarcWriterOptions opts_;
  bool warcinfo_written_ = false;
  bool closed_ = false;
};

/// Packs local files and directories into `writer` as `resource` records.
void pack_paths_to_warc(WarcWriter &writer,
                        const std::vector<std::string> &paths,
                        std::string_view base_url = "file://",
                        bool recursive = true);

/// Packs NDJSON HTTP response manifest lines into `writer` as `response`
/// records.
void pack_ndjson_to_warc(WarcWriter &writer, std::istream &in);

} // namespace xsel::warc
