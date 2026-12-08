#pragma once

#include <cstddef>
#include <fstream>
#include <istream>
#include <string>
#include <string_view>

namespace xsel::warc {

/// Abstract streaming byte source for archive readers.
class ByteSource {
public:
  virtual ~ByteSource() = default;

  /// Reads up to `max_bytes` into `dst`. Returns 0 only on EOF.
  virtual size_t read(char *dst, size_t max_bytes) = 0;

  /// Returns true once EOF has been reached.
  [[nodiscard]] virtual bool eof() const = 0;
};

/// In-memory ByteSource backed by a string or string_view.
class MemoryByteSource final : public ByteSource {
public:
  explicit MemoryByteSource(std::string data);

  size_t read(char *dst, size_t max_bytes) override;
  [[nodiscard]] bool eof() const override;

private:
  std::string data_;
  size_t pos_ = 0;
};

/// ByteSource wrapping an existing std::istream (e.g. std::cin).
class IstreamByteSource final : public ByteSource {
public:
  explicit IstreamByteSource(std::istream &stream);

  size_t read(char *dst, size_t max_bytes) override;
  [[nodiscard]] bool eof() const override;

private:
  std::istream &stream_;
  bool eof_ = false;
};

/// ByteSource reading sequentially from a filesystem path.
class FileByteSource final : public ByteSource {
public:
  explicit FileByteSource(const std::string &path);

  size_t read(char *dst, size_t max_bytes) override;
  [[nodiscard]] bool eof() const override;

private:
  std::ifstream file_;
  bool eof_ = false;
};

} // namespace xsel::warc
