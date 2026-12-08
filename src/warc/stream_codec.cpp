#include "warc/stream_codec.hpp"
#include "warc/zlib_stream.hpp"
#include "warc/zstd_stream.hpp"

#include <cstdint>

namespace xsel::warc {

std::unique_ptr<StreamDecompressor>
make_decompressor_for_magic(std::string_view prefix) {
  if (prefix.size() >= 2 &&
      static_cast<unsigned char>(prefix[0]) == 0x1f &&
      static_cast<unsigned char>(prefix[1]) == 0x8b) {
    return std::make_unique<ZlibDecompressor>(ZlibDecompressor::Mode::Gzip);
  }

  if (prefix.size() >= 4) {
    const uint32_t magic =
        static_cast<uint32_t>(static_cast<unsigned char>(prefix[0])) |
        (static_cast<uint32_t>(static_cast<unsigned char>(prefix[1])) << 8) |
        (static_cast<uint32_t>(static_cast<unsigned char>(prefix[2])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(prefix[3])) << 24);
    if (magic == 0xFD2FB528U || (magic & 0xFFFFFFF0U) == 0x184D2A50U) {
      return std::make_unique<ZstdDecompressor>();
    }
  }

  return nullptr;
}

} // namespace xsel::warc
