#include "warc/zstd_stream.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <zstd.h>

namespace xsel::warc {

namespace {

constexpr uint32_t kSkippableMagicMask = 0xFFFFFFF0U;
constexpr uint32_t kSkippableMagicBase = 0x184D2A50U;
constexpr size_t kMaxSkippablePayloadBytes = 64ULL * 1024ULL * 1024ULL;

uint32_t read_le32(const char *p) {
  return static_cast<uint32_t>(static_cast<unsigned char>(p[0])) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[1])) << 8) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[2])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[3])) << 24);
}

} // namespace

struct ZstdDecompressor::Impl {
  ZSTD_DStream *dstream = nullptr;
  ZSTD_DDict *ddict = nullptr;
  size_t total_out = 0;
  bool at_frame_boundary = true;
  bool ended = true;

  // State for parsing skippable frames (e.g. embedded dictionary frames).
  std::string skip_buf;
  uint32_t skip_expected = 0;
  bool reading_skip_payload = false;

  Impl() {
    dstream = ZSTD_createDStream();
    if (!dstream) {
      throw std::runtime_error("ZSTD_createDStream failed");
    }
  }

  ~Impl() {
    if (ddict) {
      ZSTD_freeDDict(ddict);
    }
    if (dstream) {
      ZSTD_freeDStream(dstream);
    }
  }

  Impl(const Impl &) = delete;
  Impl &operator=(const Impl &) = delete;

  void maybe_load_dictionary(const std::string &payload) {
    if (payload.size() < 4) {
      return;
    }
    if (ZSTD_getDictID_fromDict(payload.data(), payload.size()) == 0) {
      return;
    }
    ZSTD_DDict *next_dict = ZSTD_createDDict(payload.data(), payload.size());
    if (!next_dict) {
      throw std::runtime_error("ZSTD_createDDict failed for embedded dictionary");
    }
    if (ddict) {
      ZSTD_freeDDict(ddict);
    }
    ddict = next_dict;
    const size_t rc = ZSTD_DCtx_refDDict(dstream, ddict);
    if (ZSTD_isError(rc)) {
      throw std::runtime_error(std::string("ZSTD_DCtx_refDDict failed: ") +
                               ZSTD_getErrorName(rc));
    }
  }

  void run_decompress_loop(ZSTD_inBuffer &zin, std::string &out,
                           size_t max_output_bytes, bool stop_on_frame_end) {
    char out_buf[32768];
    while (zin.pos < zin.size) {
      const size_t prev_pos = zin.pos;
      ZSTD_outBuffer zout{out_buf, sizeof(out_buf), 0};
      const size_t rc = ZSTD_decompressStream(dstream, &zout, &zin);
      if (ZSTD_isError(rc)) {
        throw std::runtime_error(std::string("zstd decompress failed: ") +
                                 ZSTD_getErrorName(rc));
      }
      if (zout.pos > 0) {
        total_out += zout.pos;
        if (max_output_bytes > 0 && total_out > max_output_bytes) {
          throw std::runtime_error("Decompressed WARC output exceeds limit");
        }
        out.append(out_buf, zout.pos);
      } else if (rc > 0 && zin.pos == prev_pos) {
        throw std::runtime_error("zstd decompress made no progress");
      }
      ended = (rc == 0);
      if (rc == 0) {
        at_frame_boundary = true;
        if (stop_on_frame_end) {
          break;
        }
      }
    }
  }
};

ZstdDecompressor::ZstdDecompressor() : impl_(std::make_unique<Impl>()) {}
ZstdDecompressor::~ZstdDecompressor() = default;
ZstdDecompressor::ZstdDecompressor(ZstdDecompressor &&) noexcept = default;
ZstdDecompressor &
ZstdDecompressor::operator=(ZstdDecompressor &&) noexcept = default;

bool ZstdDecompressor::decompress_chunk(const char *in, size_t in_len,
                                        std::string &out,
                                        size_t max_output_bytes) {
  if (!impl_ || !impl_->dstream) {
    throw std::runtime_error("ZstdDecompressor is not initialized");
  }
  if (in_len == 0) {
    return impl_->ended;
  }

  size_t pos = 0;

  while (pos < in_len) {
    // Handle ongoing skippable frame payload.
    if (impl_->reading_skip_payload) {
      const size_t need = impl_->skip_expected - impl_->skip_buf.size();
      const size_t take = std::min(need, in_len - pos);
      impl_->skip_buf.append(in + pos, take);
      pos += take;
      if (impl_->skip_buf.size() == impl_->skip_expected) {
        impl_->maybe_load_dictionary(impl_->skip_buf);
        impl_->skip_buf.clear();
        impl_->skip_expected = 0;
        impl_->reading_skip_payload = false;
        impl_->at_frame_boundary = true;
        impl_->ended = true;
      } else {
        impl_->ended = false;
      }
      continue;
    }

    // At a frame boundary, check for skippable frame magic (0x184D2A50..5F).
    if (impl_->at_frame_boundary) {
      if (impl_->skip_buf.empty() && in_len - pos >= 8) {
        const uint32_t magic = read_le32(in + pos);
        if ((magic & kSkippableMagicMask) == kSkippableMagicBase) {
          const uint32_t payload_len = read_le32(in + pos + 4);
          if (payload_len > kMaxSkippablePayloadBytes) {
            throw std::runtime_error("Zstd skippable frame exceeds size limit");
          }
          pos += 8;
          impl_->skip_expected = payload_len;
          impl_->reading_skip_payload = (payload_len > 0);
          impl_->ended = (payload_len == 0);
          continue;
        }
      } else if (!impl_->skip_buf.empty() || in_len - pos < 8) {
        const size_t need = 8 - impl_->skip_buf.size();
        const size_t take = std::min(need, in_len - pos);
        impl_->skip_buf.append(in + pos, take);
        pos += take;
        if (impl_->skip_buf.size() < 8) {
          impl_->ended = false;
          break;
        }
        const uint32_t magic = read_le32(impl_->skip_buf.data());
        if ((magic & kSkippableMagicMask) == kSkippableMagicBase) {
          const uint32_t payload_len = read_le32(impl_->skip_buf.data() + 4);
          impl_->skip_buf.clear();
          if (payload_len > kMaxSkippablePayloadBytes) {
            throw std::runtime_error("Zstd skippable frame exceeds size limit");
          }
          impl_->skip_expected = payload_len;
          impl_->reading_skip_payload = (payload_len > 0);
          impl_->ended = (payload_len == 0);
          continue;
        }
        // Not a skippable frame: feed buffered 8 bytes to ZSTD_decompressStream.
        std::string header = std::move(impl_->skip_buf);
        impl_->skip_buf.clear();
        impl_->at_frame_boundary = false;
        ZSTD_inBuffer zin{header.data(), header.size(), 0};
        impl_->run_decompress_loop(zin, out, max_output_bytes, false);
        continue;
      }
    }

    // Normal zstd frame decompression.
    impl_->at_frame_boundary = false;
    ZSTD_inBuffer zin{in + pos, in_len - pos, 0};
    impl_->run_decompress_loop(zin, out, max_output_bytes, true);
    pos += zin.pos;
  }

  return impl_->ended;
}

bool ZstdDecompressor::stream_ended() const noexcept {
  return !impl_ || impl_->ended;
}

} // namespace xsel::warc
