#include "warc/buffered_stream.hpp"

#include <algorithm>
#include <stdexcept>

namespace xsel::warc {

namespace {
constexpr size_t kReadChunkSize = 65536;
} // namespace

BufferedStream::BufferedStream(std::unique_ptr<ByteSource> source,
                               size_t max_buffered_bytes)
    : source_(std::move(source)), max_buffered_bytes_(max_buffered_bytes) {
  if (!source_) {
    throw std::invalid_argument("BufferedStream requires a non-null ByteSource");
  }
}

void BufferedStream::detect_compression_if_needed() {
  if (compression_checked_) {
    return;
  }
  if (raw_buf_.size() < 4 && !source_eof_) {
    return;
  }
  compression_checked_ = true;
  decompressor_ = make_decompressor_for_magic(raw_buf_);
}

bool BufferedStream::ensure_buffered() {
  if (pos_ < buf_.size()) {
    return true;
  }
  buf_.clear();
  pos_ = 0;

  while (buf_.empty()) {
    if (!source_eof_) {
      char tmp[kReadChunkSize];
      const size_t n = source_->read(tmp, sizeof(tmp));
      if (n == 0) {
        source_eof_ = true;
      } else {
        raw_buf_.append(tmp, n);
      }
    }

    detect_compression_if_needed();

    if (!compression_checked_) {
      if (source_eof_) {
        compression_checked_ = true;
      } else {
        continue;
      }
    }

    if (pos_ > 0) {
      buf_.erase(0, pos_);
      pos_ = 0;
    }

    if (!raw_buf_.empty()) {
      if (decompressor_) {
        decompressor_->decompress_chunk(raw_buf_.data(), raw_buf_.size(), buf_);
        raw_buf_.clear();
      } else {
        buf_.swap(raw_buf_);
      }
      if (max_buffered_bytes_ > 0 && buf_.size() > max_buffered_bytes_) {
        throw std::runtime_error("Decompressed WARC stream exceeds buffer limit");
      }
    }

    if (buf_.empty() && source_eof_) {
      if (decompressor_ && !decompressor_->stream_ended()) {
        throw std::runtime_error("Truncated compressed stream in WARC input");
      }
      return false;
    }
  }
  return true;
}

bool BufferedStream::read_line(std::string &out, size_t max_bytes) {
  out.clear();
  bool any_read = false;

  while (true) {
    if (pos_ >= buf_.size() && !ensure_buffered()) {
      if (any_read && !out.empty() && out.back() == '\r') {
        out.pop_back();
      }
      return any_read;
    }

    const size_t avail = buf_.size() - pos_;
    const size_t nl = buf_.find('\n', pos_);
    if (nl != std::string::npos) {
      const size_t seg_len = nl - pos_;
      if (max_bytes > 0 && out.size() + seg_len > max_bytes) {
        throw std::runtime_error("WARC/HTTP line exceeds max_header_bytes");
      }
      out.append(buf_, pos_, seg_len);
      pos_ = nl + 1;
      if (!out.empty() && out.back() == '\r') {
        out.pop_back();
      }
      return true;
    }

    if (max_bytes > 0 && out.size() + avail > max_bytes) {
      throw std::runtime_error("WARC/HTTP line exceeds max_header_bytes");
    }
    out.append(buf_, pos_, avail);
    pos_ = buf_.size();
    any_read = true;
  }
}

bool BufferedStream::read_exact(std::string &out, size_t n) {
  out.clear();
  out.reserve(n);
  size_t remaining = n;

  while (remaining > 0) {
    if (pos_ >= buf_.size() && !ensure_buffered()) {
      return false;
    }
    const size_t take = std::min(remaining, buf_.size() - pos_);
    out.append(buf_, pos_, take);
    pos_ += take;
    remaining -= take;
  }
  return true;
}

bool BufferedStream::skip_exact(size_t n) {
  size_t remaining = n;
  while (remaining > 0) {
    if (pos_ >= buf_.size() && !ensure_buffered()) {
      return false;
    }
    const size_t take = std::min(remaining, buf_.size() - pos_);
    pos_ += take;
    remaining -= take;
  }
  return true;
}

bool BufferedStream::eof() const {
  return pos_ >= buf_.size() && source_eof_ &&
         (!decompressor_ || decompressor_->stream_ended());
}

} // namespace xsel::warc
