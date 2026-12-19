#include <catch2/catch_test_macros.hpp>

#include "warc/byte_sink.hpp"
#include "warc/byte_source.hpp"
#include "warc/stream_codec.hpp"
#include "warc/warc_reader.hpp"
#include "warc/warc_record.hpp"
#include "warc/warc_writer.hpp"
#include "warc/zlib_stream.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

size_t count_gzip_members(const std::string &data) {
  size_t count = 0;
  for (size_t i = 0; i + 1 < data.size(); ++i) {
    if (static_cast<unsigned char>(data[i]) == 0x1f &&
        static_cast<unsigned char>(data[i + 1]) == 0x8b &&
        static_cast<unsigned char>(data[i + 2]) == 0x08) {
      ++count;
    }
  }
  return count;
}

} // namespace

TEST_CASE("WarcWriter round-trips uncompressed and multi-member gzip records",
          "[warc][writer]") {
  for (bool use_gzip : {false, true}) {
    std::string archive;
    {
      auto sink = std::make_unique<xsel::warc::MemoryByteSink>(archive);
      std::unique_ptr<xsel::warc::StreamCompressor> comp;
      if (use_gzip) {
        comp = std::make_unique<xsel::warc::GzipCompressor>();
      } else {
        comp = std::make_unique<xsel::warc::NullCompressor>();
      }
      xsel::warc::WarcWriterOptions opts;
      opts.gzip = use_gzip;
      opts.write_warcinfo = true;
      xsel::warc::WarcWriter writer(std::move(sink), std::move(comp), opts);

      writer.write_resource("https://example.com/res.html",
                            "text/html; charset=utf-8",
                            "<html><body>Res</body></html>");

      xsel::warc::HeaderMap hdrs{{"Content-Type", "text/html; charset=utf-8"}};
      writer.write_response("https://example.com/resp", 200, "OK", hdrs,
                            "<html><body>Resp</body></html>");
      writer.close();
    }

    if (use_gzip) {
      // warcinfo + resource + response = 3 independent gzip members.
      REQUIRE(count_gzip_members(archive) >= 3);
    }

    xsel::warc::WarcReader reader(
        std::make_unique<xsel::warc::MemoryByteSource>(archive));
    xsel::warc::WarcRecord rec;
    std::string err;

    REQUIRE(reader.next(rec, err));
    REQUIRE(err.empty());
    REQUIRE(rec.warc_type == "warcinfo");
    REQUIRE(rec.record_id.rfind("<urn:uuid:", 0) == 0);
    REQUIRE(rec.date.size() == 20);
    REQUIRE(rec.date.back() == 'Z');

    REQUIRE(reader.next(rec, err));
    REQUIRE(err.empty());
    REQUIRE(rec.warc_type == "resource");
    REQUIRE(rec.target_uri == "https://example.com/res.html");
    REQUIRE(rec.body == "<html><body>Res</body></html>");

    REQUIRE(reader.next(rec, err));
    REQUIRE(err.empty());
    REQUIRE(rec.warc_type == "response");
    REQUIRE(rec.target_uri == "https://example.com/resp");
    REQUIRE(rec.http_status == 200);
    REQUIRE(rec.http_content_type == "text/html");
    REQUIRE(rec.body == "<html><body>Resp</body></html>");

    REQUIRE_FALSE(reader.next(rec, err));
    REQUIRE(err.empty());
  }
}

TEST_CASE("pack_paths_to_warc packs directory files with inferred MIME",
          "[warc][writer]") {
  const auto tmp_dir =
      std::filesystem::temp_directory_path() / "xsel2_test_pack_paths";
  std::filesystem::remove_all(tmp_dir);
  std::filesystem::create_directories(tmp_dir / "sub");

  {
    std::ofstream(tmp_dir / "index.html") << "<h1>Home</h1>";
    std::ofstream(tmp_dir / "sub" / "note.txt") << "plain text";
  }

  const auto out_warc = tmp_dir / "out.warc.gz";
  {
    auto writer = xsel::warc::WarcWriter::to_file(out_warc.string());
    xsel::warc::pack_paths_to_warc(
        *writer, {(tmp_dir / "index.html").string(), (tmp_dir / "sub").string()},
        "https://example.com/site/");
    writer->close();
  }

  auto reader = xsel::warc::WarcReader::from_file(out_warc.string());
  std::vector<xsel::warc::WarcRecord> recs;
  xsel::warc::WarcRecord rec;
  std::string err;
  while (reader->next(rec, err)) {
    REQUIRE(err.empty());
    if (rec.warc_type == "resource") {
      recs.push_back(std::move(rec));
    }
  }
  REQUIRE(err.empty());
  REQUIRE(recs.size() == 2);

  std::filesystem::remove_all(tmp_dir);
}

TEST_CASE("pack_ndjson_to_warc packs HTTP response manifests",
          "[warc][writer]") {
  const std::string ndjson =
      R"({"url":"https://a.test/1","status":200,"headers":{"Content-Type":"text/html"},"body":"<p>1</p>"})"
      "\n"
      R"({"url":"https://a.test/2","status":404,"reason":"Not Found","body":"missing"})"
      "\n";

  std::string archive;
  {
    auto sink = std::make_unique<xsel::warc::MemoryByteSink>(archive);
    xsel::warc::WarcWriterOptions opts;
    opts.write_warcinfo = false;
    xsel::warc::WarcWriter writer(
        std::move(sink), std::make_unique<xsel::warc::NullCompressor>(), opts);
    std::istringstream iss(ndjson);
    xsel::warc::pack_ndjson_to_warc(writer, iss);
    writer.close();
  }

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(archive));
  xsel::warc::WarcRecord rec;
  std::string err;

  REQUIRE(reader.next(rec, err));
  REQUIRE(rec.warc_type == "response");
  REQUIRE(rec.target_uri == "https://a.test/1");
  REQUIRE(rec.http_status == 200);
  REQUIRE(rec.body == "<p>1</p>");

  REQUIRE(reader.next(rec, err));
  REQUIRE(rec.warc_type == "response");
  REQUIRE(rec.target_uri == "https://a.test/2");
  REQUIRE(rec.http_status == 404);
  REQUIRE(rec.http_reason == "Not Found");
  REQUIRE(rec.body == "missing");

  REQUIRE_FALSE(reader.next(rec, err));
  REQUIRE(err.empty());
}

TEST_CASE("pack_ndjson_to_warc coerces scalar headers and write_response strips CRLF in headers",
          "[warc][writer]") {
  const std::string ndjson =
      R"({"url":"https://a.test/scalar","status":200,"headers":{"X-Num":42,"X-Flag":true,"Content-Type":"text/html"},"body":"<p>ok</p>"})"
      "\n";

  std::string archive;
  {
    auto sink = std::make_unique<xsel::warc::MemoryByteSink>(archive);
    xsel::warc::WarcWriterOptions opts;
    opts.write_warcinfo = false;
    xsel::warc::WarcWriter writer(
        std::move(sink), std::make_unique<xsel::warc::NullCompressor>(), opts);
    std::istringstream iss(ndjson);
    xsel::warc::pack_ndjson_to_warc(writer, iss);

    xsel::warc::HeaderMap dirty_headers;
    dirty_headers["X-Injected"] = "val\r\nEvil-Header: bad";
    writer.write_response("https://a.test/clean", 200, "OK\r\nBad", dirty_headers, "hi");
    writer.close();
  }

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(archive));
  xsel::warc::WarcRecord rec;
  std::string err;

  REQUIRE(reader.next(rec, err));
  REQUIRE(rec.http_headers["x-num"] == "42");
  REQUIRE(rec.http_headers["x-flag"] == "true");
  REQUIRE(rec.body == "<p>ok</p>");

  REQUIRE(reader.next(rec, err));
  REQUIRE(rec.http_reason == "OKBad");
  REQUIRE(rec.http_headers["x-injected"] == "valEvil-Header: bad");
  REQUIRE_FALSE(rec.http_headers.contains("evil-header"));
  REQUIRE(rec.body == "hi");

  REQUIRE_FALSE(reader.next(rec, err));
  REQUIRE(err.empty());
}

TEST_CASE("WarcWriter hardening: write_record strips CRLF from WARC metadata fields",
          "[warc][writer][hardening]") {
  std::string archive;
  {
    auto sink = std::make_unique<xsel::warc::MemoryByteSink>(archive);
    xsel::warc::WarcWriterOptions opts;
    opts.write_warcinfo = false;
    xsel::warc::WarcWriter writer(
        std::move(sink), std::make_unique<xsel::warc::NullCompressor>(), opts);

    xsel::warc::WarcRecord dirty;
    dirty.warc_type = "resource\r\nWARC-Injected: evil";
    dirty.target_uri = "https://a.test/\r\nBad: 1";
    dirty.warc_content_type = "text/plain\r\nEvil: 2";
    dirty.warc_headers["X-Custom"] = "v1\r\nX-Evil: 3";
    dirty.body = "ok";
    writer.write_record(dirty);
    writer.close();
  }

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(archive));
  xsel::warc::WarcRecord rec;
  std::string err;
  REQUIRE(reader.next(rec, err));
  CHECK(rec.warc_type.find('\n') == std::string::npos);
  CHECK_FALSE(rec.warc_headers.contains("warc-injected"));
  CHECK_FALSE(rec.warc_headers.contains("bad"));
  CHECK_FALSE(rec.warc_headers.contains("evil"));
  CHECK_FALSE(rec.warc_headers.contains("x-evil"));
}

TEST_CASE("WarcWriter edge branches: reason codes, MIME inference, stream/error paths, and recursive pack",
          "[warc][writer][branch]") {
  // Null sink throws
  CHECK_THROWS_AS(xsel::warc::WarcWriter(nullptr, nullptr, {}),
                  std::invalid_argument);

  // to_stream + default reason codes + empty fields defaulted + write-after-close
  {
    std::ostringstream oss;
    auto writer = xsel::warc::WarcWriter::to_stream(oss);
    for (int st : {200, 201, 204, 301, 302, 304, 400, 403, 404, 500, 418}) {
      writer->write_response("https://a.test/" + std::to_string(st), st, "", {},
                             "b");
    }
    xsel::warc::WarcRecord empty_rec;
    empty_rec.warc_type = "";
    empty_rec.warc_content_type = "";
    empty_rec.body = "raw";
    writer->write_record(empty_rec);
    writer->flush();
    writer->close();
    CHECK_THROWS_AS(writer->write_record(empty_rec), std::runtime_error);
    CHECK(oss.str().find("201 Created") != std::string::npos);
    CHECK(oss.str().find("204 No Content") != std::string::npos);
    CHECK(oss.str().find("301 Moved Permanently") != std::string::npos);
    CHECK(oss.str().find("302 Found") != std::string::npos);
    CHECK(oss.str().find("304 Not Modified") != std::string::npos);
    CHECK(oss.str().find("400 Bad Request") != std::string::npos);
    CHECK(oss.str().find("403 Forbidden") != std::string::npos);
    CHECK(oss.str().find("404 Not Found") != std::string::npos);
    CHECK(oss.str().find("500 Internal Server Error") != std::string::npos);
    CHECK(oss.str().find("418 OK") != std::string::npos);
  }

  // infer_mime_type across all extensions + recursive pack + empty base_url + missing path error
  {
    const auto tmp_dir =
        std::filesystem::temp_directory_path() / "xsel2_test_pack_mimes";
    std::filesystem::remove_all(tmp_dir);
    std::filesystem::create_directories(tmp_dir / "nested");
    const std::vector<std::string> files = {
        "a.htm", "b.xhtml", "c.xml", "d.json", "e.js",  "f.css",
        "g.md",  "h.svg",   "i.png", "j.jpg",  "k.bin", "nested/l.mjs"};
    for (const auto &f : files) {
      std::ofstream(tmp_dir / f) << "content:" << f;
    }

    std::string archive;
    xsel::warc::WarcWriter writer(
        std::make_unique<xsel::warc::MemoryByteSink>(archive), nullptr, {});
    xsel::warc::pack_paths_to_warc(writer, {tmp_dir.string()}, "",
                                   /*recursive=*/true);
    CHECK_THROWS_AS(xsel::warc::pack_paths_to_warc(
                        writer, {(tmp_dir / "missing.txt").string()}, "https://x"),
                    std::runtime_error);
    writer.close();

    CHECK(archive.find("application/xhtml+xml") != std::string::npos);
    CHECK(archive.find("application/xml") != std::string::npos);
    CHECK(archive.find("application/json") != std::string::npos);
    CHECK(archive.find("application/javascript") != std::string::npos);
    CHECK(archive.find("text/css") != std::string::npos);
    CHECK(archive.find("text/plain") != std::string::npos);
    CHECK(archive.find("image/svg+xml") != std::string::npos);
    CHECK(archive.find("image/png") != std::string::npos);
    CHECK(archive.find("image/jpeg") != std::string::npos);
    CHECK(archive.find("application/octet-stream") != std::string::npos);
    std::filesystem::remove_all(tmp_dir);
  }

  // pack_ndjson_to_warc skips blank lines
  {
    std::string archive;
    xsel::warc::WarcWriterOptions opts;
    opts.write_warcinfo = false;
    xsel::warc::WarcWriter writer(
        std::make_unique<xsel::warc::MemoryByteSink>(archive), nullptr, opts);
    std::istringstream iss("\n   \n{\"url\":\"https://x/\",\"body\":\"hi\"}\n");
    xsel::warc::pack_ndjson_to_warc(writer, iss);
    writer.close();
    CHECK(archive.find("https://x/") != std::string::npos);
  }
}
