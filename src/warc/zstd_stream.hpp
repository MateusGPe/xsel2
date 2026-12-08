#pragma once

#include "warc/stream_codec.hpp"

#include <cstddef>
#include <memory>
#include <string>

namespace xsel::warc {

/// RAII Zstandard streaming decompressor supporting multi-frame streams and
/// embedded skippable dictionary frames (FastWARC/IIPC convention).
class ZstdDecompressor final : public StreamDecompressor {
public:
  ZstdDecompressor();
  ~ZstdDecompressor() override;

  ZstdDecompressor(const ZstdDecompressor &) = delete;
  ZstdDecompressor &operator=(const ZstdDecompressor &) = delete;
  ZstdDecompressor(ZstdDecompressor &&) noexcept;
  ZstdDecompressor &operator=(ZstdDecompressor &&) noexcept;

  bool decompress_chunk(const char *in, size_t in_len, std::string &out,
                        size_t max_output_bytes = 0) override;

  [[nodiscard]] bool stream_ended() const noexcept override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace xsel::warc
