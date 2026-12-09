#include "warc/byte_source.hpp"

#include <algorithm>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <limits>
#include <stdexcept>

namespace xsel::warc {

MemoryByteSource::MemoryByteSource(std::string data) : data_(std::move(data)) {}

size_t MemoryByteSource::read(char *dst, size_t max_bytes) {
  if (pos_ >= data_.size() || max_bytes == 0) {
    return 0;
  }
  const size_t avail = data_.size() - pos_;
  const size_t n = std::min(avail, max_bytes);
  std::memcpy(dst, data_.data() + pos_, n);
  pos_ += n;
  return n;
}

bool MemoryByteSource::eof() const { return pos_ >= data_.size(); }

IstreamByteSource::IstreamByteSource(std::istream &stream) : stream_(stream) {}

size_t IstreamByteSource::read(char *dst, size_t max_bytes) {
  if (eof_ || max_bytes == 0) {
    return 0;
  }
  const size_t clamped = std::min<size_t>(
      max_bytes, static_cast<size_t>(std::numeric_limits<std::streamsize>::max()));
  stream_.read(dst, static_cast<std::streamsize>(clamped));
  if (stream_.bad()) {
    throw std::runtime_error("I/O read error on WARC input stream");
  }
  const auto got = static_cast<size_t>(stream_.gcount());
  if (got == 0) {
    eof_ = true;
  }
  return got;
}

bool IstreamByteSource::eof() const { return eof_; }

FileByteSource::FileByteSource(const std::string &path) {
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec)) {
    throw std::runtime_error("WARC path is a directory, not a file: " + path);
  }
  file_.open(path, std::ios::binary);
  if (!file_.is_open()) {
    throw std::runtime_error("Cannot open WARC file: " + path);
  }
}

size_t FileByteSource::read(char *dst, size_t max_bytes) {
  if (eof_ || max_bytes == 0) {
    return 0;
  }
  const size_t clamped = std::min<size_t>(
      max_bytes, static_cast<size_t>(std::numeric_limits<std::streamsize>::max()));
  file_.read(dst, static_cast<std::streamsize>(clamped));
  if (file_.bad()) {
    throw std::runtime_error("I/O read error on WARC input file");
  }
  const auto got = static_cast<size_t>(file_.gcount());
  if (got == 0) {
    eof_ = true;
  }
  return got;
}

bool FileByteSource::eof() const { return eof_; }

} // namespace xsel::warc
