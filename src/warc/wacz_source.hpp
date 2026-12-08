#pragma once

#include "warc/byte_source.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace xsel::warc {

/// Metadata extracted from a WACZ datapackage.json manifest.
struct WaczMetadata {
  std::string title;
  std::string desc;
  std::string created;
  std::string software;
  std::vector<std::string> archive_entries;
  std::string raw_datapackage_json;
};

/// Abstract sequence of ByteSources for multi-entry archive containers (.wacz).
class ByteSourceSequence {
public:
  virtual ~ByteSourceSequence() = default;

  /// Returns the next entry's ByteSource, or nullptr when exhausted.
  virtual std::unique_ptr<ByteSource> next_source() = 0;

  /// Returns WACZ metadata if this sequence is backed by a .wacz bundle.
  [[nodiscard]] virtual std::optional<WaczMetadata> wacz_metadata() const {
    return std::nullopt;
  }
};

/// Single-entry ByteSourceSequence wrapping one ByteSource.
class SingleByteSourceSequence final : public ByteSourceSequence {
public:
  explicit SingleByteSourceSequence(std::unique_ptr<ByteSource> source);
  std::unique_ptr<ByteSource> next_source() override;

private:
  std::unique_ptr<ByteSource> source_;
};

/// Streaming WACZ (Web Archive Collection Zipped) reader yielding each
/// archive/*.warc* entry as an independent ByteSource.
class WaczArchive final : public ByteSourceSequence {
public:
  ~WaczArchive() override;

  WaczArchive(const WaczArchive &) = delete;
  WaczArchive &operator=(const WaczArchive &) = delete;

  static std::unique_ptr<WaczArchive> from_file(const std::string &path);
  static std::unique_ptr<WaczArchive> from_memory(std::string zip_bytes);

  std::unique_ptr<ByteSource> next_source() override;
  [[nodiscard]] std::optional<WaczMetadata> wacz_metadata() const override;

private:
  struct Impl;
  explicit WaczArchive(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace xsel::warc
