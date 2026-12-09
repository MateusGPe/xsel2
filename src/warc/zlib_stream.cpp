#include "warc/zlib_stream.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <zlib.h>

namespace xsel::warc {

namespace {

int window_bits_for_mode(ZlibDecompressor::Mode mode) {
  switch (mode) {
  case ZlibDecompressor::Mode::AutoGzipZlib:
    return 32 + MAX_WBITS;
  case ZlibDecompressor::Mode::Gzip:
    return 16 + MAX_WBITS;
  case ZlibDecompressor::Mode::Deflate:
    return MAX_WBITS;
  case ZlibDecompressor::Mode::RawDeflate:
    return -MAX_WBITS;
  }
  return 16 + MAX_WBITS;
}

} // namespace

struct ZlibDecompressor::Impl {
  z_stream zs{};
  Mode mode = Mode::Gzip;
  bool initialized = false;
  bool ended = false;
  size_t total_out = 0;

  explicit Impl(Mode m) : mode(m) {
    const int rc = inflateInit2(&zs, window_bits_for_mode(mode));
    if (rc != Z_OK) {
      throw std::runtime_error("zlib inflateInit2 failed: " +
                               std::string(zs.msg ? zs.msg : "unknown error"));
    }
    initialized = true;
  }

  ~Impl() {
    if (initialized) {
      inflateEnd(&zs);
    }
  }

  Impl(const Impl &) = delete;
  Impl &operator=(const Impl &) = delete;
};

ZlibDecompressor::ZlibDecompressor(Mode mode)
    : impl_(std::make_unique<Impl>(mode)) {}

ZlibDecompressor::~ZlibDecompressor() = default;
ZlibDecompressor::ZlibDecompressor(ZlibDecompressor &&) noexcept = default;
ZlibDecompressor &
ZlibDecompressor::operator=(ZlibDecompressor &&) noexcept = default;

bool ZlibDecompressor::decompress_chunk(const char *in, size_t in_len,
                                        std::string &out,
                                        size_t max_output_bytes) {
  if (!impl_ || !impl_->initialized) {
    throw std::runtime_error("ZlibDecompressor is not initialized");
  }
  if (in_len == 0) {
    return impl_->ended;
  }

  // Feed in slices if in_len exceeds uInt::max (4 GiB).
  size_t offset = 0;
  char buf[32768];

  while (offset < in_len) {
    if (impl_->ended) {
      if (impl_->mode == Mode::Gzip || impl_->mode == Mode::AutoGzipZlib) {
        if (inflateReset(&impl_->zs) != Z_OK) {
          throw std::runtime_error("zlib inflateReset failed for next gzip member");
        }
        impl_->ended = false;
      } else {
        break;
      }
    }

    const size_t chunk = std::min<size_t>(
        in_len - offset, std::numeric_limits<uInt>::max());
    impl_->zs.next_in =
        reinterpret_cast<Bytef *>(const_cast<char *>(in + offset));
    impl_->zs.avail_in = static_cast<uInt>(chunk);

    while (impl_->zs.avail_in > 0) {
      impl_->zs.next_out = reinterpret_cast<Bytef *>(buf);
      impl_->zs.avail_out = sizeof(buf);

      const int rc = inflate(&impl_->zs, Z_NO_FLUSH);
      if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) {
        throw std::runtime_error(
            "zlib inflate error: " +
            std::string(impl_->zs.msg ? impl_->zs.msg : zError(rc)));
      }

      const size_t have = sizeof(buf) - impl_->zs.avail_out;
      if (have > 0) {
        impl_->total_out += have;
        if (max_output_bytes > 0 && impl_->total_out > max_output_bytes) {
          throw std::runtime_error("Decompressed output exceeds max_output_bytes");
        }
        out.append(buf, have);
      }

      if (rc == Z_STREAM_END) {
        impl_->ended = true;
        if (impl_->zs.avail_in > 0 &&
            (impl_->mode == Mode::Gzip || impl_->mode == Mode::AutoGzipZlib)) {
          if (inflateReset(&impl_->zs) != Z_OK) {
            throw std::runtime_error(
                "zlib inflateReset failed for next gzip member");
          }
          impl_->ended = false;
        } else {
          break;
        }
      } else if (rc == Z_BUF_ERROR && have == 0) {
        if (impl_->zs.avail_in == chunk) {
          throw std::runtime_error(
              "zlib inflate made no progress (corrupt stream)");
        }
        break;
      }
    }

    offset += chunk - impl_->zs.avail_in;
  }

  return impl_->ended;
}

bool ZlibDecompressor::stream_ended() const noexcept {
  return impl_ ? impl_->ended : true;
}

std::string decompress_buffer(std::string_view input,
                              ZlibDecompressor::Mode mode,
                              size_t max_output_bytes) {
  ZlibDecompressor dec(mode);
  std::string out;
  dec.decompress_chunk(input.data(), input.size(), out, max_output_bytes);
  if (!input.empty() && !dec.stream_ended()) {
    throw std::runtime_error("Truncated compressed stream");
  }
  return out;
}

GzipCompressor::GzipCompressor(int level) : level_(level) {}

void GzipCompressor::compress_record(std::string_view in, std::string &out) {
  z_stream zs{};
  const int rc_init = deflateInit2(&zs, level_, Z_DEFLATED, 16 + MAX_WBITS, 8,
                                   Z_DEFAULT_STRATEGY);
  if (rc_init != Z_OK) {
    throw std::runtime_error("zlib deflateInit2 failed");
  }

  struct Guard {
    z_stream *s;
    ~Guard() { deflateEnd(s); }
  } guard{&zs};

  size_t offset = 0;
  char buf[32768];
  do {
    const size_t chunk = std::min<size_t>(
        in.size() - offset, std::numeric_limits<uInt>::max());
    zs.next_in =
        reinterpret_cast<Bytef *>(const_cast<char *>(in.data() + offset));
    zs.avail_in = static_cast<uInt>(chunk);
    offset += chunk;
    const int flush = (offset == in.size()) ? Z_FINISH : Z_NO_FLUSH;

    do {
      zs.next_out = reinterpret_cast<Bytef *>(buf);
      zs.avail_out = sizeof(buf);
      const int rc = deflate(&zs, flush);
      if (rc != Z_OK && rc != Z_STREAM_END &&
          !(rc == Z_BUF_ERROR && zs.avail_out == 0)) {
        throw std::runtime_error("zlib deflate failed");
      }
      const size_t have = sizeof(buf) - zs.avail_out;
      if (have > 0) {
        out.append(buf, have);
      }
    } while (zs.avail_out == 0);
  } while (offset < in.size());
}

} // namespace xsel::warc
