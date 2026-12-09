#pragma once

#include "warc/byte_source.hpp"
#include "warc/stream_codec.hpp"

#include <cstddef>
#include <memory>
#include <string>

namespace xsel::warc {

/// Buffered streaming reader over a ByteSource with transparent compression detection.
class BufferedStream {
public:
  explicit BufferedStream(std::unique_ptr<ByteSource> source,
                          size_t max_buffered_bytes = 0);

  /// Reads one line (stripping trailing \r\n or \n). Returns false on clean EOF
  /// with no bytes read. Throws if line exceeds `max_bytes`.
  bool read_line(std::string &out, size_t max_bytes);

  /// Reads exactly `n` bytes into `out`. Returns false if EOF is reached early.
  bool read_exact(std::string &out, size_t n);

  /// Skips `n` bytes. Returns false if EOF is reached early.
  bool skip_exact(size_t n);

  [[nodiscard]] bool eof() const;

private:
  bool ensure_buffered();
  void detect_compression_if_needed();

  std::unique_ptr<ByteSource> source_;
  std::unique_ptr<StreamDecompressor> decompressor_;
  std::string raw_buf_;
  std::string buf_;
  size_t pos_ = 0;
  size_t max_buffered_bytes_ = 0;
  bool compression_checked_ = false;
  bool source_eof_ = false;
};

} // namespace xsel::warc
