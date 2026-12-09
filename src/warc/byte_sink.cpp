#include "warc/byte_sink.hpp"

#include <stdexcept>

namespace xsel::warc {

MemoryByteSink::MemoryByteSink(std::string &out) : out_(out) {}

void MemoryByteSink::write(const char *data, size_t len) {
  if (len > 0) {
    out_.append(data, len);
  }
}

OstreamByteSink::OstreamByteSink(std::ostream &stream) : stream_(stream) {}

void OstreamByteSink::write(const char *data, size_t len) {
  if (len == 0) {
    return;
  }
  stream_.write(data, static_cast<std::streamsize>(len));
  if (!stream_) {
    throw std::runtime_error("Failed writing to WARC output stream");
  }
}

void OstreamByteSink::flush() {
  stream_.flush();
  if (!stream_) {
    throw std::runtime_error("Failed flushing WARC output stream");
  }
}

void OstreamByteSink::close() { flush(); }

FileByteSink::FileByteSink(const std::string &path) {
  file_.open(path, std::ios::binary | std::ios::trunc);
  if (!file_.is_open()) {
    throw std::runtime_error("Cannot open WARC output file: " + path);
  }
}

FileByteSink::~FileByteSink() {
  if (!closed_ && file_.is_open()) {
    file_.close();
  }
}

void FileByteSink::write(const char *data, size_t len) {
  if (closed_) {
    throw std::runtime_error("Cannot write to closed FileByteSink");
  }
  if (len == 0) {
    return;
  }
  file_.write(data, static_cast<std::streamsize>(len));
  if (!file_) {
    throw std::runtime_error("Failed writing to WARC output file");
  }
}

void FileByteSink::flush() {
  if (!closed_ && file_.is_open()) {
    file_.flush();
    if (!file_) {
      throw std::runtime_error("Failed flushing WARC output file");
    }
  }
}

void FileByteSink::close() {
  if (!closed_ && file_.is_open()) {
    file_.flush();
    const bool flush_ok = static_cast<bool>(file_);
    file_.close();
    closed_ = true;
    if (!flush_ok || file_.fail()) {
      throw std::runtime_error("Failed closing WARC output file");
    }
  }
}

} // namespace xsel::warc
