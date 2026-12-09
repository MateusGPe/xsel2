#include <catch2/catch_test_macros.hpp>

#include "warc/buffered_stream.hpp"
#include "warc/byte_source.hpp"
#include "warc/http_payload.hpp"

#include <memory>
#include <string>
#include <zlib.h>

namespace {

std::string gzip_bytes(std::string_view input) {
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

} // namespace

TEST_CASE("BufferedStream reads lines and exact bytes from plain and gzip",
          "[warc][stream]") {
  const std::string data = "first\r\nsecond\n1234567890";
  for (bool compressed : {false, true}) {
    const std::string input = compressed ? gzip_bytes(data) : data;
    xsel::warc::BufferedStream stream(
        std::make_unique<xsel::warc::MemoryByteSource>(input));

    std::string line;
    REQUIRE(stream.read_line(line, 1024));
    REQUIRE(line == "first");

    REQUIRE(stream.read_line(line, 1024));
    REQUIRE(line == "second");

    std::string exact;
    REQUIRE(stream.read_exact(exact, 5));
    REQUIRE(exact == "12345");

    REQUIRE(stream.skip_exact(2));
    REQUIRE(stream.read_exact(exact, 3));
    REQUIRE(exact == "890");

    REQUIRE_FALSE(stream.read_line(line, 1024));
  }
}

TEST_CASE("BufferedStream enforces max_line_bytes", "[warc][stream]") {
  xsel::warc::BufferedStream stream(
      std::make_unique<xsel::warc::MemoryByteSource>(std::string(500, 'x') +
                                                     "\n"));
  std::string line;
  REQUIRE_THROWS(stream.read_line(line, 64));
}

TEST_CASE("parse_http_response extracts status, headers, MIME, and body",
          "[warc][http]") {
  const std::string raw =
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: Text/HTML; charset=UTF-8\r\n"
      "X-Custom: val1\r\n"
      "\r\n"
      "<html><body>Hello</body></html>";

  const auto res = xsel::warc::parse_http_response(raw);
  REQUIRE(res.status == 200);
  REQUIRE(res.reason == "OK");
  REQUIRE(res.content_type == "text/html");
  REQUIRE(res.charset == "UTF-8");
  REQUIRE(res.headers.at("x-custom") == "val1");
  REQUIRE(res.body == "<html><body>Hello</body></html>");
}

TEST_CASE("parse_http_response decodes chunked Transfer-Encoding",
          "[warc][http]") {
  const std::string raw =
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: text/html\r\n"
      "Transfer-Encoding: chunked\r\n"
      "\r\n"
      "6\r\n<html>\r\n"
      "7\r\n</html>\r\n"
      "0\r\n\r\n";

  const auto res = xsel::warc::parse_http_response(raw);
  REQUIRE(res.status == 200);
  REQUIRE(res.body == "<html></html>");
}

TEST_CASE("parse_http_response decodes gzip Content-Encoding", "[warc][http]") {
  const std::string html = "<html><h1>Compressed</h1></html>";
  const std::string raw =
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: text/html\r\n"
      "Content-Encoding: gzip\r\n"
      "\r\n" +
      gzip_bytes(html);

  const auto res = xsel::warc::parse_http_response(raw);
  REQUIRE(res.status == 200);
  REQUIRE(res.body == html);
}

TEST_CASE("parse_http_response guards against chunked size integer overflow",
          "[warc][http]") {
  const std::string raw_huge =
      "HTTP/1.1 200 OK\r\n"
      "Transfer-Encoding: chunked\r\n"
      "\r\n"
      "ffffffffffffffff\r\nhello";

  // With max_body_bytes set, huge hex chunk size must throw instead of wrapping.
  REQUIRE_THROWS_AS(xsel::warc::parse_http_response(raw_huge, 1024),
                    std::runtime_error);

  // Without max_body_bytes, truncated huge chunk appends remaining bytes safely.
  const auto res = xsel::warc::parse_http_response(raw_huge, 0);
  REQUIRE(res.body == "hello");

  // Exact boundary check: 5 + 5 == 10 fits; 5 + 6 > 10 throws.
  const std::string raw_two =
      "HTTP/1.1 200 OK\r\n"
      "Transfer-Encoding: chunked\r\n"
      "\r\n"
      "5\r\nhello\r\n"
      "5\r\nworld\r\n"
      "0\r\n\r\n";
  REQUIRE(xsel::warc::parse_http_response(raw_two, 10).body == "helloworld");
  REQUIRE_THROWS_AS(xsel::warc::parse_http_response(raw_two, 9),
                    std::runtime_error);
}
