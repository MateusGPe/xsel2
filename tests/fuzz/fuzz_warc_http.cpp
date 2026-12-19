#include "fuzz_common.hpp"
#include "warc/byte_source.hpp"
#include "warc/http_payload.hpp"
#include "warc/warc_pipeline.hpp"
#include "warc/warc_reader.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == nullptr || size <= 1u || size > xsel::fuzz::kMaxFuzzInputSize) {
    return 0;
  }

  const uint8_t mode = data[0];
  const std::string_view payload(reinterpret_cast<const char *>(data + 1u),
                                 size - 1u);

  try {
    switch (mode % 3u) {
    case 0: { // HTTP/1.x response parser (with strict body cap)
      auto resp = xsel::warc::parse_http_response(payload, 256u * 1024u);
      (void)resp;
      std::string mime;
      std::string charset;
      xsel::warc::parse_content_type_header(payload, mime, charset);
      break;
    }
    case 1: { // Streaming WARC reader
      xsel::warc::WarcLimits limits;
      limits.max_record_bytes = 512u * 1024u;
      limits.max_header_bytes = 64u * 1024u;
      auto src = std::make_unique<xsel::warc::MemoryByteSource>(
          std::string(payload));
      xsel::warc::WarcReader reader(std::move(src), limits);
      xsel::warc::WarcRecord rec;
      std::string err;
      int count = 0;
      while (count < 16 && reader.next(rec, err)) {
        (void)xsel::warc::extract_uri_host(rec.target_uri);
        ++count;
      }
      break;
    }
    case 2: { // Filter/URI helpers
      (void)xsel::warc::parse_csv_filter(payload);
      (void)xsel::warc::parse_status_filter(payload);
      (void)xsel::warc::extract_uri_host(payload);
      break;
    }
    }
  } catch (const std::exception &) {
    // Expected malformed WARC/HTTP errors are fine.
  }
  return 0;
}
