#pragma once

#include "warc/buffered_stream.hpp"
#include "warc/byte_source.hpp"
#include "warc/wacz_source.hpp"
#include "warc/warc_record.hpp"

#include <memory>
#include <optional>
#include <string>

namespace xsel::warc {

/// Streaming ISO 28500 WARC/1.0 and WARC/1.1 reader (.warc, .warc.gz,
/// .warc.zst, and .wacz).
class WarcReader {
public:
  explicit WarcReader(std::unique_ptr<ByteSource> source,
                      WarcLimits limits = {});

  explicit WarcReader(std::unique_ptr<ByteSourceSequence> sequence,
                      WarcLimits limits = {});

  /// Opens a WARC/WACZ file from disk (.warc, .warc.gz, .warc.zst, .wacz).
  static std::unique_ptr<WarcReader> from_file(const std::string &path,
                                               WarcLimits limits = {});

  /// Reads the next WARC record. Returns true if a record was read, false on
  /// clean EOF (`error_out` empty) or error (`error_out` non-empty).
  bool next(WarcRecord &out, std::string &error_out);

  /// Returns WACZ metadata when reading a .wacz bundle, or std::nullopt.
  [[nodiscard]] std::optional<WaczMetadata> wacz_metadata() const;

private:
  bool advance_stream();

  std::unique_ptr<ByteSourceSequence> sequence_;
  std::unique_ptr<BufferedStream> stream_;
  WarcLimits limits_;
};

} // namespace xsel::warc
