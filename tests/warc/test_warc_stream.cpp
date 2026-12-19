#include <catch2/catch_test_macros.hpp>

#include "warc/byte_source.hpp"
#include "warc/buffered_stream.hpp"
#include "warc/byte_sink.hpp"
#include "warc/warc_reader.hpp"
#include "warc/zlib_stream.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <zlib.h>

namespace {

std::string gzip_compress(std::string_view input, int window_bits = 16 + MAX_WBITS) {
  z_stream zs{};
  REQUIRE(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, window_bits, 8,
                       Z_DEFAULT_STRATEGY) == Z_OK);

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
    const size_t have = sizeof(buf) - zs.avail_out;
    out.append(buf, have);
  } while (zs.avail_out == 0);

  REQUIRE(rc == Z_STREAM_END);
  deflateEnd(&zs);
  return out;
}

} // namespace

TEST_CASE("MemoryByteSource reads chunks until EOF", "[warc][stream]") {
  xsel::warc::MemoryByteSource src("hello world");
  REQUIRE_FALSE(src.eof());

  char buf[5]{};
  REQUIRE(src.read(buf, sizeof(buf)) == 5);
  REQUIRE(std::string(buf, 5) == "hello");
  REQUIRE_FALSE(src.eof());

  char rest[32]{};
  REQUIRE(src.read(rest, sizeof(rest)) == 6);
  REQUIRE(std::string(rest, 6) == " world");
  REQUIRE(src.read(rest, sizeof(rest)) == 0);
  REQUIRE(src.eof());
}

TEST_CASE("IstreamByteSource reads stream until EOF", "[warc][stream]") {
  std::istringstream iss("line1\nline2\n");
  xsel::warc::IstreamByteSource src(iss);

  char buf[64]{};
  std::string total;
  while (!src.eof()) {
    const size_t n = src.read(buf, 4);
    total.append(buf, n);
  }
  REQUIRE(total == "line1\nline2\n");
}

TEST_CASE("FileByteSource reads file and rejects missing path", "[warc][stream]") {
  const auto tmp_path =
      std::filesystem::temp_directory_path() / "xsel_warc_test_file_source.txt";
  {
    std::ofstream ofs(tmp_path, std::ios::binary);
    ofs << "abc123";
  }

  {
    xsel::warc::FileByteSource src(tmp_path.string());
    char buf[16]{};
    const size_t n = src.read(buf, sizeof(buf));
    REQUIRE(std::string(buf, n) == "abc123");
    REQUIRE(src.read(buf, sizeof(buf)) == 0);
    REQUIRE(src.eof());
  }

  // Windows cannot remove a file while an open handle remains.
  std::filesystem::remove(tmp_path);
  REQUIRE_THROWS(xsel::warc::FileByteSource(tmp_path.string()));
}

TEST_CASE("ZlibDecompressor handles single and multi-member gzip", "[warc][zlib]") {
  const std::string part1 = "WARC/1.0\r\nWARC-Type: warcinfo\r\n\r\n";
  const std::string part2 = "WARC/1.0\r\nWARC-Type: response\r\n\r\n<html>ok</html>";

  const std::string gz_single = gzip_compress(part1);
  REQUIRE(xsel::warc::decompress_buffer(gz_single,
                                        xsel::warc::ZlibDecompressor::Mode::Gzip) ==
          part1);

  const std::string gz_multi = gzip_compress(part1) + gzip_compress(part2);
  REQUIRE(xsel::warc::decompress_buffer(gz_multi,
                                        xsel::warc::ZlibDecompressor::Mode::Gzip) ==
          part1 + part2);
}

TEST_CASE("ZlibDecompressor handles zlib deflate and raw deflate", "[warc][zlib]") {
  const std::string payload = "hello deflate world";
  const std::string zlib_bytes = gzip_compress(payload, MAX_WBITS);
  const std::string raw_bytes = gzip_compress(payload, -MAX_WBITS);

  REQUIRE(xsel::warc::decompress_buffer(
              zlib_bytes, xsel::warc::ZlibDecompressor::Mode::Deflate) == payload);
  REQUIRE(xsel::warc::decompress_buffer(
              raw_bytes, xsel::warc::ZlibDecompressor::Mode::RawDeflate) == payload);
}

TEST_CASE("ZlibDecompressor enforces max_output_bytes and rejects corrupt data",
          "[warc][zlib]") {
  const std::string big(1024, 'A');
  const std::string gz = gzip_compress(big);

  REQUIRE_THROWS(xsel::warc::decompress_buffer(
      gz, xsel::warc::ZlibDecompressor::Mode::Gzip, 128));
  REQUIRE_THROWS(xsel::warc::decompress_buffer(
      "\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff" "not-valid-deflate",
      xsel::warc::ZlibDecompressor::Mode::Gzip));
}

TEST_CASE("Warc stream hardening: WarcReader decompression bomb, BufferedStream trailing CR, and I/O badbit",
          "[warc][stream][hardening]") {
  // 1. WarcReader with max_record_bytes rejects decompression bomb before expanding unboundedly
  const std::string bomb_payload(256 * 1024, 'Z');
  const std::string gz_bomb = gzip_compress(bomb_payload);
  xsel::warc::WarcLimits limits;
  limits.max_record_bytes = 1024;
  xsel::warc::WarcReader bomb_reader(
      std::make_unique<xsel::warc::MemoryByteSource>(gz_bomb), limits);
  xsel::warc::WarcRecord rec;
  std::string err;
  CHECK_FALSE(bomb_reader.next(rec, err));
  CHECK_FALSE(err.empty());

  // 2. BufferedStream::read_line strips trailing \r at EOF
  std::string line;
  const std::string cr_eof = "WARC/1.0\r";
  xsel::warc::BufferedStream bs_cr(
      std::make_unique<xsel::warc::MemoryByteSource>(cr_eof));
  REQUIRE(bs_cr.read_line(line, 1024));
  CHECK(line == "WARC/1.0");

  // 3. IstreamByteSource throws on stream badbit instead of returning clean EOF
  std::istringstream bad_ss("hello");
  bad_ss.setstate(std::ios::badbit);
  xsel::warc::IstreamByteSource bad_src(bad_ss);
  char buf[16];
  CHECK_THROWS_AS(bad_src.read(buf, sizeof(buf)), std::runtime_error);
}

TEST_CASE("OstreamByteSink and FileByteSink handle writes, flushes, close, and errors",
          "[warc][sink]") {
  // OstreamByteSink normal + empty write + flush + close
  {
    std::ostringstream oss;
    xsel::warc::OstreamByteSink sink(oss);
    sink.write("", 0);
    sink.write("abc", 3);
    sink.flush();
    sink.close();
    CHECK(oss.str() == "abc");
  }
  // OstreamByteSink failure on bad stream
  {
    std::ostringstream bad_oss;
    bad_oss.setstate(std::ios::badbit);
    xsel::warc::OstreamByteSink sink(bad_oss);
    CHECK_THROWS_AS(sink.write("x", 1), std::runtime_error);
    CHECK_THROWS_AS(sink.flush(), std::runtime_error);
  }
  // FileByteSink open failure, empty write, normal write, flush, write-after-close
  {
    CHECK_THROWS_AS(
        xsel::warc::FileByteSink("/nonexistent_dir_xsel2_cov/out.warc"),
        std::runtime_error);
    const std::string path = "/tmp/xsel2_bytesink_cov_test.warc";
    {
      xsel::warc::FileByteSink sink(path);
      sink.write("", 0);
      sink.write("hello", 5);
      sink.flush();
      sink.close();
      CHECK_THROWS_AS(sink.write("more", 4), std::runtime_error);
      // second close is safe no-op
      sink.close();
    }
    std::remove(path.c_str());
  }
}

TEST_CASE("ZlibDecompressor, BufferedStream, ByteSource, and stream_codec branch coverage",
          "[warc][zlib][stream][branch]") {
  // AutoGzipZlib handles both gzip and zlib, plus empty input and trailing bytes after Deflate
  const std::string payload = "auto mode payload 123";
  CHECK(xsel::warc::decompress_buffer(
            gzip_compress(payload),
            xsel::warc::ZlibDecompressor::Mode::AutoGzipZlib) == payload);
  CHECK(xsel::warc::decompress_buffer(
            gzip_compress(payload, MAX_WBITS),
            xsel::warc::ZlibDecompressor::Mode::AutoGzipZlib) == payload);
  CHECK(xsel::warc::decompress_buffer(
            "", xsel::warc::ZlibDecompressor::Mode::Gzip)
            .empty());
  CHECK_THROWS_AS(
      xsel::warc::decompress_buffer(
          gzip_compress(payload).substr(0, 12),
          xsel::warc::ZlibDecompressor::Mode::Gzip),
      std::runtime_error);

  // Moved-from ZlibDecompressor throws on decompress_chunk and reports stream_ended()==true
  {
    xsel::warc::ZlibDecompressor a(xsel::warc::ZlibDecompressor::Mode::Gzip);
    xsel::warc::ZlibDecompressor b(std::move(a));
    CHECK(a.stream_ended());
    std::string out;
    CHECK_THROWS_AS(a.decompress_chunk("abc", 3, out), std::runtime_error);
    CHECK_FALSE(b.decompress_chunk("", 0, out));
  }

  // Trailing bytes after Deflate stream end stop cleanly without resetting
  {
    xsel::warc::ZlibDecompressor dec(xsel::warc::ZlibDecompressor::Mode::Deflate);
    const std::string with_trailing = gzip_compress("hi", MAX_WBITS) + "EXTRA";
    std::string out;
    CHECK(dec.decompress_chunk(with_trailing.data(), with_trailing.size(), out));
    CHECK(out == "hi");
    // Feeding more after end simply returns true
    CHECK(dec.decompress_chunk("MORE", 4, out));
    CHECK(out == "hi");
  }

  // GzipCompressor invalid compression level throws
  {
    xsel::warc::GzipCompressor bad_comp(999);
    std::string out;
    CHECK_THROWS_AS(bad_comp.compress_record("abc", out), std::runtime_error);
  }

  // BufferedStream null source throws; short plain input; eof(); truncated gzip throws
  CHECK_THROWS_AS(xsel::warc::BufferedStream(nullptr), std::invalid_argument);
  {
    xsel::warc::BufferedStream bs(
        std::make_unique<xsel::warc::MemoryByteSource>("ab"));
    CHECK_FALSE(bs.eof());
    std::string line;
    REQUIRE(bs.read_line(line, 10));
    CHECK(line == "ab");
    CHECK(bs.eof());
  }
  {
    const std::string trunc_gz = gzip_compress("hello world").substr(0, 10);
    xsel::warc::BufferedStream bs(
        std::make_unique<xsel::warc::MemoryByteSource>(trunc_gz));
    std::string out;
    CHECK_THROWS_AS(bs.read_exact(out, 100), std::runtime_error);
  }
  {
    // max_buffered_bytes exceeded
    xsel::warc::BufferedStream bs(
        std::make_unique<xsel::warc::MemoryByteSource>(
            gzip_compress(std::string(200, 'A'))),
        64);
    std::string line;
    CHECK_THROWS_AS(bs.read_line(line, 1024), std::runtime_error);
  }
  {
    // skip_exact past EOF returns false
    xsel::warc::BufferedStream bs(
        std::make_unique<xsel::warc::MemoryByteSource>("123"));
    CHECK_FALSE(bs.skip_exact(10));
    std::string exact;
    CHECK_FALSE(bs.read_exact(exact, 10));
  }

  // ByteSource read(..., 0) returns 0 and FileByteSource rejects directories
  {
    xsel::warc::MemoryByteSource ms("abc");
    char b[4]{};
    CHECK(ms.read(b, 0) == 0);
    std::istringstream iss("abc");
    xsel::warc::IstreamByteSource is(iss);
    CHECK(is.read(b, 0) == 0);
    const auto dir =
        std::filesystem::temp_directory_path() / "xsel_warc_dir_check";
    std::filesystem::create_directories(dir);
    CHECK_THROWS_AS(xsel::warc::FileByteSource(dir.string()), std::runtime_error);
    std::filesystem::remove_all(dir);
  }
}
