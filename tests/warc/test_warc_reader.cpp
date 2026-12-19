#include <catch2/catch_test_macros.hpp>

#include "warc/byte_source.hpp"
#include "warc/warc_reader.hpp"
#include "warc/warc_record.hpp"

#include <memory>
#include <string>
#include <vector>
#include <zlib.h>

namespace {

std::string gzip_member(std::string_view input) {
  z_stream zs{};
  REQUIRE(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS,
                       8, Z_DEFAULT_STRATEGY) == Z_OK);
  zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.data()));
  zs.avail_in = static_cast<uInt>(input.size());
  std::string out;
  char buf[4096];
  int rc = Z_OK;
  do {
    zs.next_out = reinterpret_cast<Bytef *>(buf);
    zs.avail_out = sizeof(buf);
    rc = deflate(&zs, Z_FINISH);
    REQUIRE(rc != Z_STREAM_ERROR);
    out.append(buf, sizeof(buf) - zs.avail_out);
  } while (zs.avail_out == 0);
  REQUIRE(rc == Z_STREAM_END);
  deflateEnd(&zs);
  return out;
}

std::string make_warc_record(std::string_view version,
                             std::string_view warc_type,
                             std::string_view target_uri,
                             std::string_view content_type,
                             std::string_view payload,
                             std::string_view record_id = "<urn:uuid:1111>") {
  std::string hdr;
  hdr += std::string(version) + "\r\n";
  hdr += "WARC-Type: " + std::string(warc_type) + "\r\n";
  hdr += "WARC-Record-ID: " + std::string(record_id) + "\r\n";
  hdr += "WARC-Date: 2026-01-01T00:00:00Z\r\n";
  if (!target_uri.empty()) {
    hdr += "WARC-Target-URI: " + std::string(target_uri) + "\r\n";
  }
  hdr += "Content-Type: " + std::string(content_type) + "\r\n";
  hdr += "Content-Length: " + std::to_string(payload.size()) + "\r\n";
  hdr += "\r\n";
  hdr += std::string(payload);
  hdr += "\r\n\r\n";
  return hdr;
}

} // namespace

TEST_CASE("WarcReader parses WARC/1.0 and WARC/1.1 records", "[warc][reader]") {
  const std::string http_resp =
      "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n\r\n"
      "<html><title>Hi</title></html>";
  const std::string res_html = "<html><body>Resource</body></html>";

  const std::string archive =
      make_warc_record("WARC/1.0", "warcinfo", "", "application/warc-fields",
                       "software: xsel2\r\n") +
      make_warc_record("WARC/1.0", "response", "https://example.com/a",
                       "application/http; msgtype=response", http_resp,
                       "<urn:uuid:2222>") +
      make_warc_record("WARC/1.1", "resource", "https://example.com/b",
                       "text/html; charset=utf-8", res_html, "<urn:uuid:3333>");

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(archive));

  std::vector<xsel::warc::WarcRecord> recs;
  xsel::warc::WarcRecord rec;
  std::string err;
  while (reader.next(rec, err)) {
    REQUIRE(err.empty());
    recs.push_back(std::move(rec));
  }
  REQUIRE(err.empty());
  REQUIRE(recs.size() == 3);

  REQUIRE(recs[0].warc_type == "warcinfo");
  REQUIRE(recs[0].warc_version == "WARC/1.0");

  REQUIRE(recs[1].warc_type == "response");
  REQUIRE(recs[1].target_uri == "https://example.com/a");
  REQUIRE(recs[1].record_id == "<urn:uuid:2222>");
  REQUIRE(recs[1].http_status == 200);
  REQUIRE(recs[1].http_content_type == "text/html");
  REQUIRE(recs[1].body == "<html><title>Hi</title></html>");

  REQUIRE(recs[2].warc_type == "resource");
  REQUIRE(recs[2].warc_version == "WARC/1.1");
  REQUIRE(recs[2].http_status == 0);
  REQUIRE(recs[2].http_content_type == "text/html");
  REQUIRE(recs[2].body == res_html);
}

TEST_CASE("WarcReader parses multi-member .warc.gz streams", "[warc][reader]") {
  const std::string http1 =
      "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<p>One</p>";
  const std::string http2 =
      "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<p>Two</p>";

  const std::string gz =
      gzip_member(make_warc_record("WARC/1.0", "response", "https://a.test/",
                                   "application/http; msgtype=response",
                                   http1)) +
      gzip_member(make_warc_record("WARC/1.0", "response", "https://b.test/",
                                   "application/http; msgtype=response",
                                   http2));

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(gz));

  xsel::warc::WarcRecord r1;
  xsel::warc::WarcRecord r2;
  xsel::warc::WarcRecord r3;
  std::string err;
  REQUIRE(reader.next(r1, err));
  REQUIRE(r1.body == "<p>One</p>");
  REQUIRE(reader.next(r2, err));
  REQUIRE(r2.body == "<p>Two</p>");
  REQUIRE_FALSE(reader.next(r3, err));
  REQUIRE(err.empty());
}

TEST_CASE("WarcReader enforces max_record_bytes and handles malformed records",
          "[warc][reader]") {
  const std::string big_payload(256, 'x');
  const std::string archive = make_warc_record(
      "WARC/1.0", "resource", "https://big.test/", "text/html", big_payload);

  xsel::warc::WarcLimits limits;
  limits.max_record_bytes = 64;

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(archive), limits);
  xsel::warc::WarcRecord rec;
  std::string err;
  REQUIRE_FALSE(reader.next(rec, err));
  REQUIRE_FALSE(err.empty());
}

TEST_CASE("WarcReader rejects truncated WARC header block before blank line",
          "[warc][reader]") {
  const std::string truncated =
      "WARC/1.0\r\n"
      "WARC-Type: resource\r\n"
      "Content-Length: 0\r\n"; // Missing terminating blank line

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(truncated));
  xsel::warc::WarcRecord rec;
  std::string err;
  REQUIRE_FALSE(reader.next(rec, err));
  REQUIRE_FALSE(err.empty());
}

TEST_CASE("WarcReader hardening: rejects malformed WARC version and header lines without colon",
          "[warc][reader][hardening]") {
  // Malformed version "WARC/foo"
  {
    const std::string bad_ver =
        "WARC/foo\r\n"
        "WARC-Type: resource\r\n"
        "Content-Length: 0\r\n"
        "\r\n";
    xsel::warc::WarcReader reader(
        std::make_unique<xsel::warc::MemoryByteSource>(bad_ver));
    xsel::warc::WarcRecord rec;
    std::string err;
    CHECK_FALSE(reader.next(rec, err));
    CHECK_FALSE(err.empty());
  }

  // Header line missing ':'
  {
    const std::string bad_hdr =
        "WARC/1.0\r\n"
        "MalformedHeaderWithoutColon\r\n"
        "Content-Length: 0\r\n"
        "\r\n";
    xsel::warc::WarcReader reader(
        std::make_unique<xsel::warc::MemoryByteSource>(bad_hdr));
    xsel::warc::WarcRecord rec;
    std::string err;
    CHECK_FALSE(reader.next(rec, err));
    CHECK_FALSE(err.empty());
  }
}

TEST_CASE("WarcReader error branches: null source, limits, bad length, EOF, and non-HTTP response",
          "[warc][reader][branch]") {
  // Null ByteSource and null ByteSourceSequence throw
  CHECK_THROWS_AS(xsel::warc::WarcReader(std::unique_ptr<xsel::warc::ByteSource>{}),
                  std::invalid_argument);
  CHECK_THROWS_AS(
      xsel::warc::WarcReader(std::unique_ptr<xsel::warc::ByteSourceSequence>{}),
      std::invalid_argument);

  auto run_expect_err = [](std::string_view raw, xsel::warc::WarcLimits lim = {}) {
    xsel::warc::WarcReader r(
        std::make_unique<xsel::warc::MemoryByteSource>(std::string(raw)), lim);
    xsel::warc::WarcRecord rec;
    std::string err;
    CHECK_FALSE(r.next(rec, err));
    CHECK_FALSE(err.empty());
    return err;
  };

  // Missing WARC/ prefix
  run_expect_err("HTTP/1.1 200 OK\r\n\r\n");
  // Blank lines before malformed line
  run_expect_err("\r\n\r\nNOTWARC\r\n");
  // Header block exceeding max_header_bytes
  {
    xsel::warc::WarcLimits lim;
    lim.max_header_bytes = 32;
    run_expect_err("WARC/1.0\r\nX-Long-Header: 12345678901234567890\r\n\r\n", lim);
  }
  // Invalid Content-Length
  run_expect_err("WARC/1.0\r\nContent-Length: nope\r\n\r\n");
  // Missing Content-Length
  run_expect_err("WARC/1.0\r\nWARC-Type: resource\r\n\r\n");
  // Content-Length exceeds max_record_bytes
  {
    xsel::warc::WarcLimits lim;
    lim.max_record_bytes = 10;
    run_expect_err("WARC/1.0\r\nContent-Length: 100\r\n\r\n", lim);
  }
  // Unexpected EOF inside payload
  run_expect_err("WARC/1.0\r\nContent-Length: 10\r\n\r\nabc");

  // Non-HTTP response record parses warc content-type directly and preserves raw body
  {
    const std::string raw =
        "WARC/1.0\r\n"
        "WARC-Type: response\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Length: 5\r\n"
        "\r\nhello";
    xsel::warc::WarcReader r(
        std::make_unique<xsel::warc::MemoryByteSource>(raw));
    xsel::warc::WarcRecord rec;
    std::string err;
    REQUIRE(r.next(rec, err));
    CHECK(rec.http_content_type == "text/plain");
    CHECK(rec.http_charset == "utf-8");
    CHECK(rec.body == "hello");
    CHECK_FALSE(r.wacz_metadata().has_value());
  }
}
