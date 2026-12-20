#include <catch2/catch_test_macros.hpp>

#include "warc/byte_sink.hpp"
#include "warc/byte_source.hpp"
#include "warc/stream_codec.hpp"
#include "warc/wacz_source.hpp"
#include "warc/warc_reader.hpp"
#include "warc/warc_writer.hpp"
#include "warc/zlib_stream.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <miniz.h>
#include <string>
#include <vector>
#include <zstd.h>

namespace {

std::string make_warc_bytes(std::string_view uri, std::string_view body,
                            bool gzip) {
  std::string out;
  auto sink = std::make_unique<xsel::warc::MemoryByteSink>(out);
  std::unique_ptr<xsel::warc::StreamCompressor> comp;
  if (gzip) {
    comp = std::make_unique<xsel::warc::GzipCompressor>();
  } else {
    comp = std::make_unique<xsel::warc::NullCompressor>();
  }
  xsel::warc::WarcWriterOptions opts;
  opts.gzip = gzip;
  opts.write_warcinfo = false;
  xsel::warc::WarcWriter writer(std::move(sink), std::move(comp), opts);
  writer.write_response(uri, 200, "OK", {{"Content-Type", "text/html"}}, body);
  writer.close();
  return out;
}

std::string zstd_compress(std::string_view in) {
  std::string out(ZSTD_compressBound(in.size()), '\0');
  const size_t n = ZSTD_compress(out.data(), out.size(), in.data(), in.size(), 3);
  REQUIRE(!ZSTD_isError(n));
  out.resize(n);
  return out;
}

std::string build_sample_wacz() {
  mz_zip_archive zip{};
  REQUIRE(mz_zip_writer_init_heap(&zip, 0, 0));

  const std::string datapackage =
      R"({"profile":"data-package","title":"Sample WACZ","desc":"Test bundle","created":"2026-01-01T00:00:00Z","software":"xsel2-test","resources":[{"name":"data.warc","path":"archive/01.warc"},{"name":"data2.warc.gz","path":"archive/02.warc.gz"},{"name":"data3.warc.zst","path":"archive/03.warc.zst"}]})";
  REQUIRE(mz_zip_writer_add_mem(&zip, "datapackage.json", datapackage.data(),
                                datapackage.size(),
                                static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));

  const std::string cdx = "com,example)/ 20260101000000 {}\n";
  REQUIRE(mz_zip_writer_add_mem(&zip, "indexes/index.cdx", cdx.data(),
                                cdx.size(),
                                static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));

  const std::string w1 =
      make_warc_bytes("https://example.com/1", "<h1>One</h1>", false);
  const std::string w2 =
      make_warc_bytes("https://example.com/2", "<h1>Two</h1>", true);
  const std::string w3 = zstd_compress(
      make_warc_bytes("https://example.com/3", "<h1>Three</h1>", false));

  REQUIRE(mz_zip_writer_add_mem(&zip, "archive/01.warc", w1.data(), w1.size(),
                                MZ_NO_COMPRESSION));
  REQUIRE(mz_zip_writer_add_mem(&zip, "archive/02.warc.gz", w2.data(),
                                w2.size(), MZ_NO_COMPRESSION));
  REQUIRE(mz_zip_writer_add_mem(&zip, "archive/03.warc.zst", w3.data(),
                                w3.size(), MZ_NO_COMPRESSION));

  void *buf = nullptr;
  size_t len = 0;
  REQUIRE(mz_zip_writer_finalize_heap_archive(&zip, &buf, &len));
  std::string result(static_cast<const char *>(buf), len);
  mz_free(buf);
  mz_zip_writer_end(&zip);
  return result;
}

} // namespace

TEST_CASE("WarcReader transparently reads .wacz bundles from memory and disk",
          "[warc][wacz]") {
  const std::string wacz = build_sample_wacz();

  // 1. From memory (auto-detects PK\x03\x04).
  {
    xsel::warc::WarcReader reader(
        std::make_unique<xsel::warc::MemoryByteSource>(wacz));
    const auto meta = reader.wacz_metadata();
    REQUIRE(meta.has_value());
    REQUIRE(meta->title == "Sample WACZ");
    REQUIRE(meta->desc == "Test bundle");
    REQUIRE(meta->archive_entries.size() == 3);

    std::vector<std::string> urls;
    std::vector<std::string> bodies;
    xsel::warc::WarcRecord rec;
    std::string err;
    while (reader.next(rec, err)) {
      REQUIRE(err.empty());
      urls.push_back(rec.target_uri);
      bodies.push_back(rec.body);
    }
    REQUIRE(err.empty());
    REQUIRE(urls == std::vector<std::string>{
                        "https://example.com/1", "https://example.com/2",
                        "https://example.com/3"});
    REQUIRE(bodies == std::vector<std::string>{"<h1>One</h1>", "<h1>Two</h1>",
                                               "<h1>Three</h1>"});
  }

  // 2. From disk.
  const auto tmp_path =
      std::filesystem::temp_directory_path() / "xsel2_test_sample.wacz";
  {
    std::ofstream ofs(tmp_path, std::ios::binary);
    ofs.write(wacz.data(), static_cast<std::streamsize>(wacz.size()));
  }
  {
    auto reader = xsel::warc::WarcReader::from_file(tmp_path.string());
    REQUIRE(reader->wacz_metadata().has_value());
    size_t count = 0;
    xsel::warc::WarcRecord rec;
    std::string err;
    while (reader->next(rec, err)) {
      REQUIRE(err.empty());
      ++count;
    }
    REQUIRE(err.empty());
    REQUIRE(count == 3);
  }
  std::filesystem::remove(tmp_path);
}

TEST_CASE("WarcReader reports error on corrupt .wacz ZIP bytes",
          "[warc][wacz]") {
  const std::string bad_zip = "PK\x03\x04" "corrupt_zip_payload";
  REQUIRE_THROWS(xsel::warc::WarcReader(
      std::make_unique<xsel::warc::MemoryByteSource>(bad_zip)));
}
