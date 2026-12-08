#pragma once

#include <cstddef>
#include <fstream>
#include <ostream>
#include <string>

namespace xsel::warc {

/// Abstract streaming byte sink for archive writers.
class ByteSink {
public:
  virtual ~ByteSink() = default;

  virtual void write(const char *data, size_t len) = 0;
  virtual void flush() = 0;
  virtual void close() = 0;
};

/// In-memory ByteSink appending to a caller-owned std::string.
class MemoryByteSink final : public ByteSink {
public:
  explicit MemoryByteSink(std::string &out);

  void write(const char *data, size_t len) override;
  void flush() override {}
  void close() override {}

private:
  std::string &out_;
};

/// ByteSink wrapping an existing std::ostream (e.g. std::cout).
class OstreamByteSink final : public ByteSink {
public:
  explicit OstreamByteSink(std::ostream &stream);

  void write(const char *data, size_t len) override;
  void flush() override;
  void close() override;

private:
  std::ostream &stream_;
};

/// ByteSink writing sequentially to a filesystem path.
class FileByteSink final : public ByteSink {
public:
  explicit FileByteSink(const std::string &path);
  ~FileByteSink() override;

  void write(const char *data, size_t len) override;
  void flush() override;
  void close() override;

private:
  std::ofstream file_;
  bool closed_ = false;
};

} // namespace xsel::warc
