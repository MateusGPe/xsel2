#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace xsel::warc {

/// Abstract streaming decompressor for compressed WARC byte streams.
class StreamDecompressor {
public:
  virtual ~StreamDecompressor() = default;

  /// Feeds compressed bytes and appends decompressed output to `out`.
  /// Returns true when the current stream/frame finished.
  virtual bool decompress_chunk(const char *in, size_t in_len, std::string &out,
                                size_t max_output_bytes = 0) = 0;

  /// Returns true if the stream/frame ended cleanly with no trailing partial data.
  [[nodiscard]] virtual bool stream_ended() const noexcept = 0;
};

/// Abstract per-record compressor for WARC writing.
class StreamCompressor {
public:
  virtual ~StreamCompressor() = default;

  /// Compresses `in` and appends the compressed bytes to `out`.
  virtual void compress_record(std::string_view in, std::string &out) = 0;
};

/// Pass-through compressor for uncompressed .warc output.
class NullCompressor final : public StreamCompressor {
public:
  void compress_record(std::string_view in, std::string &out) override {
    out.append(in);
  }
};

/// Returns a StreamDecompressor matching the magic bytes at `prefix`, or
/// nullptr if `prefix` does not match a known compressed format.
[[nodiscard]] std::unique_ptr<StreamDecompressor>
make_decompressor_for_magic(std::string_view prefix);

} // namespace xsel::warc
