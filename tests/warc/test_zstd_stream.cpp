#include <catch2/catch_test_macros.hpp>

#include "warc/buffered_stream.hpp"
#include "warc/byte_source.hpp"
#include "warc/stream_codec.hpp"
#include "warc/warc_reader.hpp"
#include "warc/zstd_stream.hpp"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <zdict.h>
#include <zstd.h>

namespace {

std::string zstd_compress_frame(std::string_view input, int level = 3) {
  const size_t bound = ZSTD_compressBound(input.size());
  std::string out(bound, '\0');
  const size_t written =
      ZSTD_compress(out.data(), out.size(), input.data(), input.size(), level);
  REQUIRE(!ZSTD_isError(written));
  out.resize(written);
  return out;
}

std::string make_skippable_frame(uint32_t magic, std::string_view payload) {
  std::string frame;
  frame.resize(8 + payload.size());
  const uint32_t len = static_cast<uint32_t>(payload.size());
  std::memcpy(frame.data(), &magic, 4);
  std::memcpy(frame.data() + 4, &len, 4);
  if (!payload.empty()) {
    std::memcpy(frame.data() + 8, payload.data(), payload.size());
  }
  return frame;
}

std::string make_warc_record(std::string_view uri, std::string_view body) {
  const std::string http =
      "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n\r\n" +
      std::string(body);
  std::string rec;
  rec += "WARC/1.1\r\n";
  rec += "WARC-Type: response\r\n";
  rec += "WARC-Record-ID: <urn:uuid:1234>\r\n";
  rec += "WARC-Date: 2026-01-01T00:00:00Z\r\n";
  rec += "WARC-Target-URI: " + std::string(uri) + "\r\n";
  rec += "Content-Type: application/http; msgtype=response\r\n";
  rec += "Content-Length: " + std::to_string(http.size()) + "\r\n";
  rec += "\r\n";
  rec += http;
  rec += "\r\n\r\n";
  return rec;
}

} // namespace

TEST_CASE("ZstdDecompressor handles single and multi-frame streams",
          "[warc][zstd]") {
  const std::string part1 = "Hello WARC Zstd Part 1. ";
  const std::string part2 = "Hello WARC Zstd Part 2.";
  const std::string combined =
      zstd_compress_frame(part1) + zstd_compress_frame(part2);

  xsel::warc::ZstdDecompressor dec;
  std::string out;
  for (size_t i = 0; i < combined.size(); i += 7) {
    const size_t n = std::min<size_t>(7, combined.size() - i);
    dec.decompress_chunk(combined.data() + i, n, out);
  }
  REQUIRE(dec.stream_ended());
  REQUIRE(out == part1 + part2);
}

TEST_CASE("ZstdDecompressor handles embedded skippable dictionary frames",
          "[warc][zstd]") {
  // Build a small dictionary from repetitive HTML samples.
  std::string samples;
  std::vector<size_t> sample_sizes;
  for (int i = 0; i < 40; ++i) {
    std::string s = "<html><head><title>Page " + std::to_string(i) +
                    "</title></head><body><h1>Heading</h1></body></html>";
    samples += s;
    sample_sizes.push_back(s.size());
  }

  std::string dict(1024, '\0');
  const size_t dict_size = ZDICT_trainFromBuffer(
      dict.data(), dict.size(), samples.data(), sample_sizes.data(),
      sample_sizes.size());
  REQUIRE(!ZDICT_isError(dict_size));
  dict.resize(dict_size);

  const std::string payload =
      "<html><head><title>Page 99</title></head><body><h1>Dict</h1></body></html>";

  ZSTD_CDict *cdict = ZSTD_createCDict(dict.data(), dict.size(), 3);
  REQUIRE(cdict != nullptr);
  ZSTD_CCtx *cctx = ZSTD_createCCtx();
  REQUIRE(cctx != nullptr);
  std::string compressed(ZSTD_compressBound(payload.size()), '\0');
  const size_t csize = ZSTD_compress_usingCDict(
      cctx, compressed.data(), compressed.size(), payload.data(), payload.size(),
      cdict);
  REQUIRE(!ZSTD_isError(csize));
  compressed.resize(csize);
  ZSTD_freeCCtx(cctx);
  ZSTD_freeCDict(cdict);

  const std::string stream =
      make_skippable_frame(0x184D2A5DU, dict) + compressed;

  xsel::warc::ZstdDecompressor dec;
  std::string out;
  REQUIRE(dec.decompress_chunk(stream.data(), stream.size(), out));
  REQUIRE(dec.stream_ended());
  REQUIRE(out == payload);
}

TEST_CASE("ZstdDecompressor enforces max_output_bytes and detects truncation",
          "[warc][zstd]") {
  const std::string raw(4096, 'Z');
  const std::string compressed = zstd_compress_frame(raw);

  xsel::warc::ZstdDecompressor dec_limit;
  std::string out;
  REQUIRE_THROWS(
      dec_limit.decompress_chunk(compressed.data(), compressed.size(), out, 512));

  xsel::warc::ZstdDecompressor dec_trunc;
  std::string out2;
  dec_trunc.decompress_chunk(compressed.data(), compressed.size() - 3, out2);
  REQUIRE_FALSE(dec_trunc.stream_ended());
}

TEST_CASE("WarcReader transparently reads .warc.zst via BufferedStream",
          "[warc][zstd][reader]") {
  const std::string r1 = make_warc_record("https://example.com/1", "<h1>One</h1>");
  const std::string r2 = make_warc_record("https://example.com/2", "<h1>Two</h1>");
  const std::string archive = zstd_compress_frame(r1) + zstd_compress_frame(r2);

  xsel::warc::WarcReader reader(
      std::make_unique<xsel::warc::MemoryByteSource>(archive));
  xsel::warc::WarcRecord rec;
  std::string err;

  REQUIRE(reader.next(rec, err));
  REQUIRE(err.empty());
  REQUIRE(rec.target_uri == "https://example.com/1");
  REQUIRE(rec.body == "<h1>One</h1>");

  REQUIRE(reader.next(rec, err));
  REQUIRE(err.empty());
  REQUIRE(rec.target_uri == "https://example.com/2");
  REQUIRE(rec.body == "<h1>Two</h1>");

  REQUIRE_FALSE(reader.next(rec, err));
  REQUIRE(err.empty());
}

TEST_CASE("ZstdDecompressor edge branches: moved-from, skippable frames, streaming header, and corrupt data",
          "[warc][zstd][branch]") {
  // Moved-from ZstdDecompressor throws and stream_ended() is true
  {
    xsel::warc::ZstdDecompressor a;
    xsel::warc::ZstdDecompressor b(std::move(a));
    CHECK(a.stream_ended());
    std::string out;
    CHECK_THROWS_AS(a.decompress_chunk("x", 1, out), std::runtime_error);
    CHECK(b.decompress_chunk("", 0, out));
  }

  // Zero-length skippable frame
  {
    const std::string frame =
        make_skippable_frame(0x184D2A50U, "") + zstd_compress_frame("after-empty");
    xsel::warc::ZstdDecompressor dec;
    std::string out;
    CHECK(dec.decompress_chunk(frame.data(), frame.size(), out));
    CHECK(out == "after-empty");
  }

  // Skippable frame with non-dict payload (<4 bytes and >=4 bytes) fed 1 byte at a time
  {
    const std::string stream =
        make_skippable_frame(0x184D2A51U, "hi") +
        make_skippable_frame(0x184D2A52U, "not-a-zstd-dict") +
        zstd_compress_frame("payload-ok");
    xsel::warc::ZstdDecompressor dec;
    std::string out;
    for (char c : stream) {
      dec.decompress_chunk(&c, 1, out);
    }
    CHECK(dec.stream_ended());
    CHECK(out == "payload-ok");
  }

  // Oversized skippable frame (> 64 MiB) rejected immediately (both direct and buffered header paths)
  {
    std::string huge_hdr(8, '\0');
    const uint32_t magic = 0x184D2A50U;
    const uint32_t huge_len = 65U * 1024U * 1024U;
    std::memcpy(huge_hdr.data(), &magic, 4);
    std::memcpy(huge_hdr.data() + 4, &huge_len, 4);

    xsel::warc::ZstdDecompressor dec1;
    std::string out1;
    CHECK_THROWS_AS(dec1.decompress_chunk(huge_hdr.data(), huge_hdr.size(), out1),
                    std::runtime_error);

    xsel::warc::ZstdDecompressor dec2;
    std::string out2;
    dec2.decompress_chunk(huge_hdr.data(), 3, out2);
    CHECK_THROWS_AS(dec2.decompress_chunk(huge_hdr.data() + 3, 5, out2),
                    std::runtime_error);
  }

  // Corrupt zstd frame throws
  {
    const std::string corrupt(
        "\x28\xB5\x2F\xFD\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF",
        18);
    xsel::warc::ZstdDecompressor dec;
    std::string out;
    CHECK_THROWS_AS(dec.decompress_chunk(corrupt.data(), corrupt.size(), out),
                    std::runtime_error);
  }

  // stream_codec magic detection: short prefix, plain, gzip, zstd, skippable
  CHECK(xsel::warc::make_decompressor_for_magic("a") == nullptr);
  CHECK(xsel::warc::make_decompressor_for_magic("abc") == nullptr);
  CHECK(xsel::warc::make_decompressor_for_magic("HTTP/1.1") == nullptr);
  CHECK(xsel::warc::make_decompressor_for_magic("\x1f\x8b\x08\x00") != nullptr);
  CHECK(xsel::warc::make_decompressor_for_magic("\x28\xB5\x2F\xFD") != nullptr);
  CHECK(xsel::warc::make_decompressor_for_magic("\x50\x2A\x4D\x18") != nullptr);
}
