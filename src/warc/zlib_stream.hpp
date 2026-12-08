#pragma once

#include "warc/stream_codec.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace xsel::warc {

/// RAII zlib decompressor supporting multi-member gzip and deflate streams.
class ZlibDecompressor final : public StreamDecompressor {
public:
  enum class Mode {
    AutoGzipZlib,
    Gzip,
    Deflate,
    RawDeflate,
  };

  explicit ZlibDecompressor(Mode mode = Mode::Gzip);
  ~ZlibDecompressor() override;

  ZlibDecompressor(const ZlibDecompressor &) = delete;
  ZlibDecompressor &operator=(const ZlibDecompressor &) = delete;
  ZlibDecompressor(ZlibDecompressor &&) noexcept;
  ZlibDecompressor &operator=(ZlibDecompressor &&) noexcept;

  /// Feeds compressed bytes and appends decompressed output to `out`.
  /// Returns true when the current stream/member finished (and resets for the
  /// next member in multi-member gzip streams if more input remains).
  bool decompress_chunk(const char *in, size_t in_len, std::string &out,
                        size_t max_output_bytes = 0) override;

  [[nodiscard]] bool stream_ended() const noexcept override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/// Convenience helper to decompress an entire in-memory buffer.
[[nodiscard]] std::string
decompress_buffer(std::string_view input,
                  ZlibDecompressor::Mode mode = ZlibDecompressor::Mode::Gzip,
                  size_t max_output_bytes = 0);

/// Per-record gzip member compressor for multi-member .warc.gz output.
class GzipCompressor final : public StreamCompressor {
public:
  explicit GzipCompressor(int level = -1);
  void compress_record(std::string_view in, std::string &out) override;

private:
  int level_;
};

} // namespace xsel::warc
