#include "common/aes128.hpp"
#include "common/file_utils.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::filesystem::path make_temp_file_path(const std::string &name) {
  return std::filesystem::temp_directory_path() / ("xsel2_test_" + name);
}

} // namespace

TEST_CASE("parse_hex_16 validates length, hex digits, and optional 0x prefix",
          "[common][aes128]") {
  const auto k1 =
      xsel::common::parse_hex_16("2b7e151628aed2a6abf7158809cf4f3c", "key");
  const auto k2 =
      xsel::common::parse_hex_16("0x2b7e151628aed2a6abf7158809cf4f3c", "key");
  REQUIRE(k1 == k2);
  REQUIRE(k1[0] == 0x2b);
  REQUIRE(k1[15] == 0x3c);

  REQUIRE_THROWS_AS(xsel::common::parse_hex_16("2b7e", "key"),
                    std::invalid_argument);
  REQUIRE_THROWS_AS(xsel::common::parse_hex_16("2b7e151628aed2a6abf7158809cf4f3", "key"),
                    std::invalid_argument);
  REQUIRE_THROWS_AS(xsel::common::parse_hex_16("zz7e151628aed2a6abf7158809cf4f3c", "key"),
                    std::invalid_argument);
}

TEST_CASE("aes128_cbc_decrypt decrypts NIST SP 800-38A CBC vector and checks padding",
          "[common][aes128]") {
  // NIST SP 800-38A F.2.2 CBC-AES128.Decrypt (first block).
  const auto key =
      xsel::common::parse_hex_16("2b7e151628aed2a6abf7158809cf4f3c", "key");
  const auto iv =
      xsel::common::parse_hex_16("000102030405060708090a0b0c0d0e0f", "iv");

  const std::string ct_hex = "7649abac8119b246cee98e9b12e9197d";
  std::string ct;
  REQUIRE(xsel::common::hex_decode(ct_hex, ct));

  const std::string expected_pt_hex = "6bc1bee22e409f96e93d7e117393172a";
  std::string expected_pt;
  REQUIRE(xsel::common::hex_decode(expected_pt_hex, expected_pt));

  REQUIRE(xsel::common::aes128_cbc_decrypt(ct, key, iv, /*pkcs7_unpad=*/false) ==
          expected_pt);

  // Empty ciphertext returns empty string.
  REQUIRE(xsel::common::aes128_cbc_decrypt("", key, iv).empty());

  // Non-multiple of 16 bytes throws.
  REQUIRE_THROWS_AS(xsel::common::aes128_cbc_decrypt("short", key, iv),
                    std::runtime_error);

  // Invalid PKCS#7 padding throws when pkcs7_unpad=true (last byte of expected_pt is 0x2a > 16).
  REQUIRE_THROWS_AS(xsel::common::aes128_cbc_decrypt(ct, key, iv, /*pkcs7_unpad=*/true),
                    std::runtime_error);
}

TEST_CASE("read_file_bytes reads regular and empty files and throws on missing",
          "[common][file_utils]") {
  const auto empty_path = make_temp_file_path("empty.bin");
  const auto data_path = make_temp_file_path("data.bin");
  const auto missing_path = make_temp_file_path("does_not_exist_12345.bin");

  std::filesystem::remove(empty_path);
  std::filesystem::remove(data_path);
  std::filesystem::remove(missing_path);

  {
    std::ofstream ofs(empty_path, std::ios::binary);
    REQUIRE(ofs.is_open());
  }
  {
    std::ofstream ofs(data_path, std::ios::binary);
    REQUIRE(ofs.is_open());
    const std::string payload("hello\0world\n", 12);
    ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
  }

  REQUIRE(xsel::common::read_file_bytes(empty_path).empty());
  REQUIRE(xsel::common::read_file_bytes(data_path) ==
          std::string("hello\0world\n", 12));
  REQUIRE_THROWS_AS(xsel::common::read_file_bytes(missing_path),
                    std::runtime_error);

  std::filesystem::remove(empty_path);
  std::filesystem::remove(data_path);
}

TEST_CASE("aes128_cbc_decrypt validates PKCS#7 padding in full detail",
          "[common][aes128][branch]") {
  const auto key =
      xsel::common::parse_hex_16("2b7e151628aed2a6abf7158809cf4f3c", "key");
  const auto iv =
      xsel::common::parse_hex_16("000102030405060708090a0b0c0d0e0f", "iv");

  // Use the NIST plaintext block to derive a valid ciphertext for any 16-byte plaintext
  // by XORing the IV: decrypt(ct, key, iv') = D_k(ct) ^ iv' = (pt ^ iv) ^ iv'
  std::string ct;
  REQUIRE(xsel::common::hex_decode("7649abac8119b246cee98e9b12e9197d", ct));
  std::string nist_pt;
  REQUIRE(xsel::common::hex_decode("6bc1bee22e409f96e93d7e117393172a", nist_pt));

  auto make_iv_for_plaintext = [&](const std::array<uint8_t, 16> &desired) {
    std::array<uint8_t, 16> forged{};
    for (size_t i = 0; i < 16; ++i) {
      forged[i] = static_cast<uint8_t>(static_cast<uint8_t>(nist_pt[i]) ^
                                       iv[i] ^ desired[i]);
    }
    return forged;
  };

  // Valid 5-byte PKCS#7 padding: "hello world" (11 bytes) + 5x 0x05
  std::array<uint8_t, 16> p5{'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o',
                             'r', 'l', 'd', 5,   5,   5,   5,   5};
  CHECK(xsel::common::aes128_cbc_decrypt(ct, key, make_iv_for_plaintext(p5),
                                         true) == "hello world");

  // Valid full-block 16-byte PKCS#7 padding -> empty string
  std::array<uint8_t, 16> p16{};
  p16.fill(16);
  CHECK(xsel::common::aes128_cbc_decrypt(ct, key, make_iv_for_plaintext(p16),
                                         true)
            .empty());

  // Invalid pad == 0
  std::array<uint8_t, 16> p0{};
  p0.fill(0);
  CHECK_THROWS_AS(
      xsel::common::aes128_cbc_decrypt(ct, key, make_iv_for_plaintext(p0), true),
      std::runtime_error);

  // Invalid pad == 17 (> 16)
  std::array<uint8_t, 16> p17{};
  p17.fill(17);
  CHECK_THROWS_AS(xsel::common::aes128_cbc_decrypt(
                      ct, key, make_iv_for_plaintext(p17), true),
                  std::runtime_error);

  // Mismatched padding byte in the middle of the padding trailer
  std::array<uint8_t, 16> pbad{'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h',
                               'i', 'j', 'k', 'l', 4,   9,   4,   4};
  CHECK_THROWS_AS(xsel::common::aes128_cbc_decrypt(
                      ct, key, make_iv_for_plaintext(pbad), true),
                  std::runtime_error);
}

#if defined(__unix__) || defined(__APPLE__)
#include <csignal>
#include <sys/stat.h>
#include <thread>
TEST_CASE("read_file_bytes reads non-seekable FIFO streams across buffer boundaries",
          "[common][file_utils][branch]") {
  const auto prev_sigpipe = std::signal(SIGPIPE, SIG_IGN);
  const auto fifo_path = make_temp_file_path("stream_fifo");
  std::filesystem::remove(fifo_path);
  REQUIRE(::mkfifo(fifo_path.c_str(), 0600) == 0);

  // > 65536 bytes to exercise multiple loop iterations in non-seekable read path
  const std::string payload(70000, 'X');
  std::thread writer([&]() {
    std::ofstream ofs(fifo_path, std::ios::binary);
    ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
  });

  const std::string actual = xsel::common::read_file_bytes(fifo_path);
  writer.join();
  std::filesystem::remove(fifo_path);
  std::signal(SIGPIPE, prev_sigpipe);

  CHECK(actual.size() == payload.size());
  CHECK(actual == payload);

  // Directory cannot be read as regular file bytes
  const auto dir_path = make_temp_file_path("test_dir");
  std::filesystem::create_directories(dir_path);
  CHECK_THROWS_AS(xsel::common::read_file_bytes(dir_path), std::runtime_error);
  std::filesystem::remove_all(dir_path);
}
#endif
