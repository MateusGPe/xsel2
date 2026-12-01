#include "common/aes128.hpp"
#include "common/fuzzy.hpp"
#include "common/hex_utils.hpp"
#include "common/json_utils.hpp"
#include "common/number_parse.hpp"
#include "common/string_utils.hpp"
#include "common/utf.hpp"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

TEST_CASE("utf8_encode and utf8_iterate round-trip codepoints", "[common][utf]") {
  const int32_t codepoints[] = {0x00, 0x41, 0x7F, 0x80, 0x00E9, 0x07FF,
                                0x0800, 0x20AC, 0xFFFF, 0x10000, 0x1F600,
                                0x10FFFF};
  for (int32_t cp : codepoints) {
    char buf[4]{};
    size_t len = 0;
    REQUIRE(utf8_encode(cp, buf, &len) == 0);
    REQUIRE(len >= 1);
    REQUIRE(len <= 4);
    REQUIRE(utf8_check_string(buf, len) == 1);

    int32_t decoded = -1;
    const char *next = utf8_iterate(buf, len, &decoded);
    REQUIRE(next == buf + len);
    CHECK(decoded == cp);
  }

  // Invalid codepoints
  char buf[4]{};
  size_t len = 0;
  CHECK(utf8_encode(-1, buf, &len) == -1);
  CHECK(utf8_encode(0x110000, buf, &len) == -1);
}

TEST_CASE("utf8_check_string rejects overlong, surrogate, and truncated UTF-8",
          "[common][utf]") {
  // Valid ASCII + multi-byte
  const std::string valid = "Hello \xE2\x82\xAC \xF0\x9F\x98\x80";
  CHECK(utf8_check_string(valid.data(), valid.size()) == 1);

  // Overlong 2-byte encoding of '/'
  const char overlong[] = {'\xC0', '\xAF'};
  CHECK(utf8_check_string(overlong, 2) == 0);

  // UTF-16 surrogate U+D800 encoded in UTF-8
  const char surrogate[] = {'\xED', '\xA0', '\x80'};
  CHECK(utf8_check_string(surrogate, 3) == 0);

  // Truncated 3-byte sequence
  const char truncated[] = {'\xE2', '\x82'};
  CHECK(utf8_check_string(truncated, 2) == 0);

  // Stray continuation byte
  const char continuation[] = {'\x80'};
  CHECK(utf8_check_string(continuation, 1) == 0);
}

TEST_CASE("dump_string escapes control chars, quotes, and non-ASCII",
          "[common][utf]") {
  const std::string input = "a\\b\"c\n\t\x01\xC3\xA9\xF0\x9F\x98\x80/";
  std::ostringstream oss;
  dump_string(input.data(), input.size(), oss);
  CHECK(oss.str() == R"(a\\b\"c\n\t\u0001\u00E9\uD83D\uDE00/)");
}

TEST_CASE("is_empty_json identifies empty containers, strings, and null",
          "[common][json_utils]") {
  CHECK(xsel::common::is_empty_json(jsoncons::json::null()));
  CHECK(xsel::common::is_empty_json(jsoncons::json("")));
  CHECK(xsel::common::is_empty_json(jsoncons::json::array()));
  CHECK(xsel::common::is_empty_json(jsoncons::json::object()));

  CHECK_FALSE(xsel::common::is_empty_json(jsoncons::json(false)));
  CHECK_FALSE(xsel::common::is_empty_json(jsoncons::json(0)));
  CHECK_FALSE(xsel::common::is_empty_json(jsoncons::json("x")));
  CHECK_FALSE(xsel::common::is_empty_json(jsoncons::json::parse("[1]")));
  CHECK_FALSE(xsel::common::is_empty_json(jsoncons::json::parse(R"({"a":1})")));
}

TEST_CASE("canonical_json_key is key-order invariant and enforces depth",
          "[common][json_utils]") {
  const auto a = jsoncons::json::parse(R"({"b": [1, {"y": 2, "x": "hi\n"}], "a": true})");
  const auto b = jsoncons::json::parse(R"({"a": true, "b": [1, {"x": "hi\n", "y": 2}]})");
  CHECK(xsel::common::canonical_json_key(a) ==
        xsel::common::canonical_json_key(b));

  // Depth guard
  jsoncons::json deep = 1;
  for (int i = 0; i < xsel::common::MAX_JSON_DEPTH + 5; ++i) {
    jsoncons::json wrap = jsoncons::json::array();
    wrap.push_back(std::move(deep));
    deep = std::move(wrap);
  }
  CHECK_THROWS_AS((void)xsel::common::canonical_json_key(deep),
                  std::runtime_error);
}

TEST_CASE("compare_json compares large integers without double precision loss",
          "[common][json_utils]") {
  const jsoncons::json i1(int64_t{9007199254740992LL}); // 2^53
  const jsoncons::json i2(int64_t{9007199254740993LL}); // 2^53 + 1
  CHECK(xsel::common::compare_json(i1, i2) < 0);
  CHECK(xsel::common::compare_json(i2, i1) > 0);
  CHECK(xsel::common::compare_json(i1, i1) == 0);

  const jsoncons::json umax(UINT64_MAX);
  const jsoncons::json umax_minus1(UINT64_MAX - 1ULL);
  CHECK(xsel::common::compare_json(umax_minus1, umax) < 0);
  CHECK(xsel::common::compare_json(umax, umax_minus1) > 0);

  const jsoncons::json neg(int64_t{-5});
  const jsoncons::json pos_u(uint64_t{5});
  CHECK(xsel::common::compare_json(neg, pos_u) < 0);
  CHECK(xsel::common::compare_json(pos_u, neg) > 0);

  const jsoncons::json s1("apple");
  const jsoncons::json s2("banana");
  CHECK(xsel::common::compare_json(s1, s2) < 0);
}

TEST_CASE("next_unique_key and json_to_string behave as expected",
          "[common][json_utils]") {
  jsoncons::json obj = jsoncons::json::parse(R"({"x": 1, "x_0": 2})");
  CHECK(xsel::common::next_unique_key(obj, "y") == "y");
  CHECK(xsel::common::next_unique_key(obj, "x") == "x_1");
  CHECK(xsel::common::next_unique_key(jsoncons::json::array(), "x") == "x");

  CHECK(xsel::common::json_to_string(jsoncons::json("abc")) == "abc");
  CHECK(xsel::common::json_to_string(jsoncons::json(42)) == "42");
  CHECK(xsel::common::json_to_string(jsoncons::json(true)) == "true");
  CHECK(xsel::common::json_to_string(jsoncons::json::null()) == "null");
}

TEST_CASE("hex_utils and check_json_depth handle valid and invalid inputs",
          "[common][hex]") {
  CHECK_NOTHROW(xsel::common::check_json_depth(xsel::common::MAX_JSON_DEPTH, "ok"));
  CHECK_THROWS_AS(
      xsel::common::check_json_depth(xsel::common::MAX_JSON_DEPTH + 1, "deep"),
      std::runtime_error);

  const uint8_t bytes[] = {0x00, 0x0f, 0xa5, 0xff};
  CHECK(xsel::common::bytes_to_hex(bytes) == "000fa5ff");
}

TEST_CASE("compare_json handles mixed int64/uint64/double and NaN ordering",
          "[common][json_utils][edge]") {
  const jsoncons::json big_i(int64_t{9007199254740993LL}); // 2^53 + 1
  const jsoncons::json dbl_2_53(9007199254740992.0);        // 2^53
  CHECK(xsel::common::compare_json(big_i, dbl_2_53) > 0);
  CHECK(xsel::common::compare_json(dbl_2_53, big_i) < 0);

  const jsoncons::json neg_inf(-std::numeric_limits<double>::infinity());
  const jsoncons::json pos_inf(std::numeric_limits<double>::infinity());
  const jsoncons::json nan_val(std::numeric_limits<double>::quiet_NaN());
  const jsoncons::json min_i(std::numeric_limits<int64_t>::min());
  const jsoncons::json max_u(std::numeric_limits<uint64_t>::max());

  CHECK(xsel::common::compare_json(neg_inf, min_i) < 0);
  CHECK(xsel::common::compare_json(min_i, neg_inf) > 0);
  CHECK(xsel::common::compare_json(max_u, pos_inf) < 0);
  CHECK(xsel::common::compare_json(pos_inf, max_u) > 0);

  // NaN obeys strict weak ordering (sorts after finite/infinite numbers)
  CHECK(xsel::common::compare_json(pos_inf, nan_val) < 0);
  CHECK(xsel::common::compare_json(nan_val, pos_inf) > 0);
  CHECK(xsel::common::compare_json(nan_val, nan_val) == 0);
}

TEST_CASE("append_utf8_codepoint replaces surrogates and out-of-range values",
          "[common][utf][edge]") {
  std::string out;
  xsel::common::append_utf8_codepoint(out, 0xD800u);
  xsel::common::append_utf8_codepoint(out, 0xDFFFu);
  xsel::common::append_utf8_codepoint(out, 0x110000u);
  CHECK(out == "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD");
  CHECK(utf8_check_string(out.data(), out.size()) == 1);
}

TEST_CASE("utf8_check_string rejects 3-byte/4-byte overlong and >U+10FFFF",
          "[common][utf][edge]") {
  CHECK(utf8_check_string("", 0) == 1);
  const char overlong3[] = {'\xE0', '\x80', '\xAF'};
  CHECK(utf8_check_string(overlong3, 3) == 0);
  const char overlong4[] = {'\xF0', '\x80', '\x80', '\xAF'};
  CHECK(utf8_check_string(overlong4, 4) == 0);
  const char too_high[] = {'\xF4', '\x90', '\x80', '\x80'}; // U+110000
  CHECK(utf8_check_string(too_high, 4) == 0);
}

TEST_CASE("strip_c_comments handles strings, escapes, EOF, and preserve_newlines",
          "[common][string_utils][edge]") {
  CHECK(xsel::common::strip_c_comments(R"("http://x" // comment at eof)") ==
        R"("http://x" )");
  CHECK(xsel::common::strip_c_comments(R"('a/*b*/c' /* c1 */ 'd\"/*e*/')") ==
        R"('a/*b*/c'  'd\"/*e*/')");
  CHECK(xsel::common::strip_c_comments("a /* unterminated\nline2") == "a ");
  CHECK(xsel::common::strip_c_comments("a /* l1\nl2 */ b", true, true, true) ==
        "a \n b");
  CHECK(xsel::common::strip_c_comments("a /* l1\nl2 */ b", true, true, false) ==
        "a  b");
}

TEST_CASE("hex_nibble handles valid and boundary invalid characters",
          "[common][hex][edge]") {
  CHECK(xsel::common::hex_nibble('0') == 0);
  CHECK(xsel::common::hex_nibble('9') == 9);
  CHECK(xsel::common::hex_nibble('a') == 10);
  CHECK(xsel::common::hex_nibble('f') == 15);
  CHECK(xsel::common::hex_nibble('A') == 10);
  CHECK(xsel::common::hex_nibble('F') == 15);
  CHECK(xsel::common::hex_nibble('/') == -1);
  CHECK(xsel::common::hex_nibble(':') == -1);
  CHECK(xsel::common::hex_nibble('g') == -1);
  CHECK(xsel::common::hex_nibble('G') == -1);
  CHECK(xsel::common::hex_nibble('\0') == -1);
}

TEST_CASE("fuzzy matching handles empty, UTF-8, case sensitivity, and errors",
          "[common][fuzzy][edge]") {
  using namespace xsel::common;
  CHECK(parse_fuzzy_algo("jw") == FuzzyAlgo::JaroWinkler);
  CHECK(parse_fuzzy_algo("lev") == FuzzyAlgo::Levenshtein);
  CHECK_THROWS_AS(parse_fuzzy_algo("soundex"), std::invalid_argument);

  CHECK(levenshtein_distance("", "") == 0);
  CHECK(levenshtein_distance("", "abc") == 3);
  CHECK(levenshtein_similarity("", "") == 1.0);
  CHECK(jaro_winkler_similarity("", "") == 1.0);
  CHECK(jaro_winkler_similarity("abc", "") == 0.0);
  CHECK(jaro_winkler_similarity("abc", "xyz") == 0.0);

  CHECK(levenshtein_distance("AbC", "abc", false) == 0);
  CHECK(levenshtein_distance("AbC", "abc", true) == 2);

  // Multi-byte UTF-8 codepoints should be counted as 1 codepoint each, not bytes
  CHECK(levenshtein_distance("caf\xC3\xA9", "cafe") == 1);
}

TEST_CASE("compare_json handles negative zero, fractions, and exact int64/double boundaries",
          "[common][json_utils][edge]") {
  CHECK(xsel::common::compare_json(jsoncons::json(-0.0), jsoncons::json(0.0)) == 0);
  CHECK(xsel::common::compare_json(jsoncons::json(42), jsoncons::json(42.5)) < 0);
  CHECK(xsel::common::compare_json(jsoncons::json(-42), jsoncons::json(-42.5)) > 0);

  const jsoncons::json min_i(std::numeric_limits<int64_t>::min());
  const jsoncons::json min_i_dbl(-9223372036854775808.0);
  CHECK(xsel::common::compare_json(min_i, min_i_dbl) == 0);

  const jsoncons::json max_i(std::numeric_limits<int64_t>::max());
  const jsoncons::json pow2_63(9223372036854775808.0);
  CHECK(xsel::common::compare_json(max_i, pow2_63) < 0);
  CHECK(xsel::common::compare_json(pow2_63, max_i) > 0);
}

TEST_CASE("Hardening: parse_hex_4 overflow, utf8_encode surrogates, dump_string recovery, and compare_json total order",
          "[common][hardening]") {
  // parse_hex_4 must not wrap around when pos is near SIZE_MAX
  CHECK(xsel::common::parse_hex_4("1234", std::string_view::npos) == -1);
  CHECK(xsel::common::parse_hex_4("1234", std::numeric_limits<size_t>::max() - 1) == -1);

  // utf8_encode must reject UTF-16 surrogates
  char buf[4]{};
  size_t len = 0;
  CHECK(utf8_encode(0xD800, buf, &len) == -1);
  CHECK(utf8_encode(0xDFFF, buf, &len) == -1);

  // dump_string replaces invalid UTF-8 bytes with \uFFFD and continues
  const std::string bad_utf8 = "a\xFFz";
  std::ostringstream oss;
  dump_string(bad_utf8.data(), bad_utf8.size(), oss);
  CHECK(oss.str() == R"(a\uFFFDz)");

  // compare_json provides strict weak ordering across heterogeneous types
  std::vector<jsoncons::json> mixed = {
      jsoncons::json::parse(R"({"b": 1})"),
      jsoncons::json("2"),
      jsoncons::json(10),
      jsoncons::json::parse("[2]"),
      jsoncons::json(true),
      jsoncons::json::null(),
      jsoncons::json("10"),
      jsoncons::json(2),
      jsoncons::json(false),
      jsoncons::json::parse("[1]"),
      jsoncons::json::parse(R"({"a": 1})"),
  };
  std::sort(mixed.begin(), mixed.end(),
            [](const jsoncons::json &a, const jsoncons::json &b) {
              return xsel::common::compare_json(a, b) < 0;
            });

  REQUIRE(mixed.size() == 11);
  CHECK(mixed[0].is_null());
  CHECK(mixed[1] == jsoncons::json(false));
  CHECK(mixed[2] == jsoncons::json(true));
  CHECK(mixed[3] == jsoncons::json(2));
  CHECK(mixed[4] == jsoncons::json(10));
  CHECK(mixed[5] == jsoncons::json("10"));
  CHECK(mixed[6] == jsoncons::json("2"));
  CHECK(mixed[7] == jsoncons::json::parse("[1]"));
  CHECK(mixed[8] == jsoncons::json::parse("[2]"));
  CHECK(mixed[9] == jsoncons::json::parse(R"({"a": 1})"));
  CHECK(mixed[10] == jsoncons::json::parse(R"({"b": 1})"));
}

TEST_CASE("parse_double parses valid floats and rejects invalid or non-finite inputs",
          "[common][number_parse]") {
  double val = 0.0;

  REQUIRE(xsel::common::parse_double("0", val));
  CHECK(val == 0.0);

  REQUIRE(xsel::common::parse_double("-42.5", val));
  CHECK(val == -42.5);

  REQUIRE(xsel::common::parse_double("1.25e3", val));
  CHECK(val == 1250.0);

  // Strictness: reject empty, leading/trailing whitespace, '+', hex floats,
  // partial matches, overflow, and non-finite literals.
  CHECK_FALSE(xsel::common::parse_double("", val));
  CHECK_FALSE(xsel::common::parse_double(" 1.5", val));
  CHECK_FALSE(xsel::common::parse_double("1.5 ", val));
  CHECK_FALSE(xsel::common::parse_double("+1.5", val));
  CHECK_FALSE(xsel::common::parse_double("0x1.0p0", val));
  CHECK_FALSE(xsel::common::parse_double("-0x1.0p0", val));
  CHECK_FALSE(xsel::common::parse_double("12abc", val));
  CHECK_FALSE(xsel::common::parse_double("inf", val));
  CHECK_FALSE(xsel::common::parse_double("nan", val));
  CHECK_FALSE(xsel::common::parse_double("1e500", val));
}

TEST_CASE("hex_decode handles valid, prefixed, and invalid hex", "[common][hex]") {
  std::string out;
  REQUIRE(xsel::common::hex_decode("48656c6c6f", out));
  CHECK(out == "Hello");

  REQUIRE(xsel::common::hex_decode("0X4142", out, /*allow_0x_prefix=*/true));
  CHECK(out == "AB");

  REQUIRE(xsel::common::hex_decode("", out));
  CHECK(out.empty());

  CHECK_FALSE(xsel::common::hex_decode("0x4142", out, /*allow_0x_prefix=*/false));
  CHECK_FALSE(xsel::common::hex_decode("abc", out));
  CHECK_FALSE(xsel::common::hex_decode("zzzz", out));
}

TEST_CASE("trim_ws_sv and trim_ws strip ASCII whitespace", "[common][string]") {
  CHECK(xsel::common::trim_ws_sv("  \t\r\nhello world\n\t ") == "hello world");
  CHECK(xsel::common::trim_ws_sv("   \t\n ") == "");
  CHECK(xsel::common::trim_ws_sv("") == "");
  CHECK(xsel::common::trim_ws("  abc  ") == "abc");
}

TEST_CASE("reverse_utf8 reverses by UTF-8 codepoints", "[common][string]") {
  CHECK(xsel::common::reverse_utf8("") == "");
  CHECK(xsel::common::reverse_utf8("a") == "a");
  CHECK(xsel::common::reverse_utf8("hello") == "olleh");
  CHECK(xsel::common::reverse_utf8("moc.éfac@olleh") == "hello@café.com");
  CHECK(xsel::common::reverse_utf8("a😀b") == "b😀a");
  // Truncated trailing UTF-8 sequence is preserved safely without OOB read.
  const std::string truncated = std::string("a") + "\xF0\x9F";
  CHECK(xsel::common::reverse_utf8(truncated) == std::string("\xF0\x9F") + "a");
}

TEST_CASE("append_utf8_codepoint encodes valid and rejects invalid codepoints",
          "[common][utf]") {
  std::string out;
  REQUIRE(xsel::common::append_utf8_codepoint(0x41, out));
  REQUIRE(xsel::common::append_utf8_codepoint(0x00E9, out));
  REQUIRE(xsel::common::append_utf8_codepoint(0x1F600, out));
  CHECK(out == "Aé😀");

  CHECK_FALSE(xsel::common::append_utf8_codepoint(0xD800, out));
  CHECK_FALSE(xsel::common::append_utf8_codepoint(0x110000, out));
}

TEST_CASE("utf8_iterate rejects invalid sequences instead of reading out of bounds",
          "[common][utf][edge]") {
  struct Case { std::string bytes; const char *what; };
  const Case cases[] = {
      {std::string("\xC0\xAF", 2), "overlong 2-byte"},
      {std::string("\xE0\x80\xAF", 3), "overlong 3-byte"},
      {std::string("\xED\xA0\x80", 3), "UTF-16 surrogate"},
      {std::string("\xF4\x90\x80\x80", 4), "above U+10FFFF"},
      {std::string("\xE2\x82", 2), "truncated 3-byte"},
      {std::string("\xF0\x9F\x98", 3), "truncated 4-byte"},
      {std::string("\x80", 1), "stray continuation"},
      {std::string("\xFF", 1), "invalid lead byte"},
  };
  for (const auto &c : cases) {
    INFO(c.what);
    int32_t cp = 0x7FFF;
    // Exact-size heap copy lets ASan flag any over-read.
    std::vector<char> buf(c.bytes.begin(), c.bytes.end());
    const char *next = utf8_iterate(buf.data(), buf.size(), &cp);
    CHECK(next == nullptr);
    CHECK(utf8_check_string(buf.data(), buf.size()) == 0);
  }
}

TEST_CASE("fuzzy functions treat invalid UTF-8 bytes as individual code points",
          "[common][fuzzy][edge]") {
  const std::string bad("ab\xFF\xFE", 4);
  const auto cps = xsel::common::decode_codepoints(bad);
  REQUIRE(cps.size() == 4);
  CHECK(cps[0] == 'a');
  CHECK(cps[2] == 0xFF);
  CHECK(cps[3] == 0xFE);
  CHECK(xsel::common::levenshtein_distance(bad, bad) == 0);
  CHECK(xsel::common::levenshtein_distance(bad, "ab") == 2);
  CHECK(xsel::common::jaro_winkler_similarity(bad, bad) == 1.0);
  CHECK(xsel::common::levenshtein_similarity("", "") == 1.0);
  CHECK(xsel::common::jaro_winkler_similarity("", "x") == 0.0);
  CHECK(xsel::common::levenshtein_distance("ABC", "abc", true) == 3);
  CHECK(xsel::common::levenshtein_distance("ABC", "abc", false) == 0);
}

TEST_CASE("parse_double rejects malformed numeric text", "[common][number][edge]") {
  double out = 123.0;
  for (const char *s : {"", "-", ".", "e5", "1e", "1e+", "nan", "inf", "-inf",
                        "1e999", " 1", "1 ", "0x10", "1,5", "--1"}) {
    INFO("input='" << s << "'");
    CHECK_FALSE(xsel::common::parse_double(s, out));
  }
  CHECK(out == 123.0); // untouched on failure
  REQUIRE(xsel::common::parse_double("-0.5e1", out));
  CHECK(out == -5.0);
}

TEST_CASE("hex helpers reject odd length, non-hex digits, and short input",
          "[common][hex][edge]") {
  std::string out = "stale";
  CHECK_FALSE(xsel::common::hex_decode("abc", out));
  CHECK_FALSE(xsel::common::hex_decode("zz", out));
  CHECK(out.empty()); // failed decodes clear the output
  out = "stale";
  CHECK(xsel::common::hex_decode("0x", out, true)); // prefix only -> empty payload
  CHECK(out.empty());
  CHECK(xsel::common::parse_hex_4("12", 0) == -1);
  CHECK(xsel::common::parse_hex_4("1234", 1) == -1);
  CHECK(xsel::common::parse_hex_4("1234", 100) == -1);
  CHECK(xsel::common::parse_hex_4("00FF", 0) == 0xFF);
  const std::vector<uint8_t> bytes{0x00, 0x0F, 0xA5, 0xFF};
  CHECK(xsel::common::bytes_to_hex(bytes) == "000fa5ff");
  CHECK(xsel::common::bytes_to_hex({}).empty());
}

TEST_CASE("aes128 parse_hex_16 and aes128_cbc_decrypt cover NIST vectors and edge cases",
          "[common][aes128]") {
  // parse_hex_16: 32-char lower/upper with/without 0x/0X
  const auto k1 = xsel::common::parse_hex_16(
      "2b7e151628aed2a6abf7158809cf4f3c", "key");
  const auto k2 = xsel::common::parse_hex_16(
      "0x2B7E151628AED2A6ABF7158809CF4F3C", "key");
  const auto k3 = xsel::common::parse_hex_16(
      "0X2B7E151628AED2A6ABF7158809CF4F3C", "key");
  CHECK(k1 == k2);
  CHECK(k1 == k3);
  CHECK(k1[0] == 0x2b);
  CHECK(k1[15] == 0x3c);

  for (const char *bad_hex : {"abc", "zz00112233445566778899aabbccddeeff",
                              "00112233445566778899aabbccddee",
                              "00112233445566778899aabbccddeeff00"}) {
    bool threw_with_label = false;
    try {
      (void)xsel::common::parse_hex_16(bad_hex, "my_iv");
    } catch (const std::invalid_argument &e) {
      threw_with_label = std::string(e.what()).find("my_iv") != std::string::npos;
    }
    CHECK(threw_with_label);
  }

  // NIST SP 800-38A F.2.2 (CBC-AES128.Decrypt, 2 blocks)
  const auto iv = xsel::common::parse_hex_16(
      "000102030405060708090a0b0c0d0e0f", "iv");
  std::string ct;
  REQUIRE(xsel::common::hex_decode(
      "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2", ct));
  std::string expected_pt;
  REQUIRE(xsel::common::hex_decode(
      "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51",
      expected_pt));
  CHECK(xsel::common::aes128_cbc_decrypt(ct, k1, iv, false) == expected_pt);

  // Empty ciphertext returns ""
  CHECK(xsel::common::aes128_cbc_decrypt("", k1, iv, true).empty());
  // Non-multiple of 16 throws
  CHECK_THROWS_AS(xsel::common::aes128_cbc_decrypt("short", k1, iv, false),
                  std::runtime_error);
}

TEST_CASE("fuzzy_similarity, jaro_winkler_similarity, and levenshtein_similarity",
          "[common][fuzzy]") {
  using namespace xsel::common;
  CHECK(parse_fuzzy_algo("jaro_winkler") == FuzzyAlgo::JaroWinkler);
  CHECK(parse_fuzzy_algo("levenshtein") == FuzzyAlgo::Levenshtein);
  CHECK(parse_fuzzy_algo("edit") == FuzzyAlgo::Levenshtein);
  CHECK_THROWS_AS(parse_fuzzy_algo(""), std::invalid_argument);
  CHECK_THROWS_AS(parse_fuzzy_algo("JW"), std::invalid_argument);

  const double jw_martha = jaro_winkler_similarity("MARTHA", "MARHTA");
  CHECK(jw_martha > 0.94);
  CHECK(jw_martha < 1.0);
  const double jw_dwayne = jaro_winkler_similarity("DWAYNE", "DUANE");
  CHECK(jw_dwayne > 0.80);
  CHECK(jw_dwayne < 0.90);
  const double jw_dixon = jaro_winkler_similarity("DIXON", "DICKSONX");
  CHECK(jw_dixon > 0.75);
  CHECK(jw_dixon < 0.85);
  CHECK(jaro_winkler_similarity("a", "a") == 1.0);
  CHECK(jaro_winkler_similarity("a", "b") == 0.0);
  CHECK(jaro_winkler_similarity("abcdef", "abcdez") > 0.9);
  CHECK(jaro_winkler_similarity("Martha", "martha", true) < 1.0);
  CHECK(jaro_winkler_similarity("Martha", "martha", false) == 1.0);

  CHECK(levenshtein_similarity("abc", "abc") == 1.0);
  CHECK(levenshtein_similarity("abc", "xyz") == 0.0);
  const double lev_ks = levenshtein_similarity("kitten", "sitting");
  CHECK(lev_ks > 0.55);
  CHECK(lev_ks < 0.60);
  CHECK(fuzzy_similarity("kitten", "sitting", FuzzyAlgo::Levenshtein, true) ==
        lev_ks);
  CHECK(fuzzy_similarity("Martha", "martha", FuzzyAlgo::JaroWinkler, false) ==
        1.0);
  // ASCII-only case folding: non-ASCII É vs é remains distinct
  CHECK(levenshtein_similarity("\xC3\x89", "\xC3\xA9", false) < 1.0);
}

TEST_CASE("json_utils compare_json, canonical_json_key, and helpers edge cases",
          "[common][json]") {
  using namespace xsel::common;
  // Arrays & objects comparison
  CHECK(compare_json(jsoncons::json::parse("[1]"),
                     jsoncons::json::parse("[1, 2]")) < 0);
  CHECK(compare_json(jsoncons::json::parse("[]"),
                     jsoncons::json::parse("[1]")) < 0);
  CHECK(compare_json(jsoncons::json::parse("[1, 2]"),
                     jsoncons::json::parse("[1, 2]")) == 0);
  CHECK(compare_json(jsoncons::json::parse(R"({"b":2,"a":1})"),
                     jsoncons::json::parse(R"({"a":1,"b":2})")) == 0);
  CHECK(compare_json(jsoncons::json::parse(R"({"a":1})"),
                     jsoncons::json::parse(R"({"a":1,"b":2})")) < 0);
  CHECK(compare_json(jsoncons::json::parse(R"({"a":1})"),
                     jsoncons::json::parse(R"({"a":2})")) < 0);

  // compare_uint_double via compare_json
  CHECK(compare_json(jsoncons::json(uint64_t{42}), jsoncons::json(-1.0)) > 0);
  CHECK(compare_json(jsoncons::json(uint64_t{42}), jsoncons::json(42.5)) < 0);
  CHECK(compare_json(jsoncons::json(uint64_t{42}), jsoncons::json(1e25)) < 0);

  // MAX_JSON_DEPTH guard
  CHECK_THROWS_AS(
      compare_json(jsoncons::json(1), jsoncons::json(1), MAX_JSON_DEPTH + 1),
      std::runtime_error);
  CHECK_NOTHROW(canonical_json_key(jsoncons::json(1), MAX_JSON_DEPTH));
  CHECK_THROWS_AS(canonical_json_key(jsoncons::json(1), MAX_JSON_DEPTH + 1),
                  std::runtime_error);

  // Control-char escaping in object keys
  jsoncons::json ctrl_obj = jsoncons::json::object();
  ctrl_obj["\b\f\r\t\"\\\x01"] = 1;
  CHECK(canonical_json_key(ctrl_obj).find("\\b\\f\\r\\t\\\"\\\\\\u0001") !=
        std::string::npos);

  CHECK(json_to_string(jsoncons::json::parse("[1,2]")) == "[1,2]");
  CHECK(json_to_string(jsoncons::json::parse(R"({"a":1})")) == R"({"a":1})");
  CHECK_FALSE(is_empty_json(jsoncons::json(" ")));
  jsoncons::json obj = jsoncons::json::object();
  obj["x"] = 1;
  CHECK(next_unique_key(obj, "x") == "x_0");
}

TEST_CASE("string_utils, utf, hex_utils, and number_parse additional edge cases",
          "[common][string][utf][number]") {
  using namespace xsel::common;
  CHECK(strip_c_comments("a /* b */\n// c\nd", false, true) == "a /* b */\n\nd");
  CHECK(strip_c_comments("a /* b */\n// c\nd", true, false) == "a \n// c\nd");
  CHECK(strip_c_comments("a / b") == "a / b");
  CHECK(strip_c_comments("\"abc\\") == "\"abc\\");

  std::ostringstream oss_dump;
  dump_string("\b\f\r\x7F", 4, oss_dump);
  CHECK(oss_dump.str() == "\\b\\f\\r\x7F");
  std::ostringstream oss_empty;
  dump_string("", 0, oss_empty);
  CHECK(oss_empty.str().empty());
  CHECK(trim_ws_sv("\f\v hi \v\f") == "hi");
  CHECK(reverse_utf8("a\xE2\x82\xAC" "b") == "b\xE2\x82\xAC" "a");
  CHECK(reverse_utf8(std::string("a\xFF\x80", 3)).size() == 3);

  std::string u8;
  append_utf8_codepoint(u8, 0x1F600);
  CHECK(u8 == "\xF0\x9F\x98\x80");
  const char *empty_s = "";
  CHECK(utf8_iterate(empty_s, 0, nullptr) == empty_s);

  double d = 1.0;
  REQUIRE(parse_double("-0", d));
  CHECK(d == 0.0);
  REQUIRE(parse_double("-0.0", d));
  CHECK(d == 0.0);
  REQUIRE(parse_double("5e-324", d));
  CHECK(d > 0.0);
  const std::string long_num = "1." + std::string(70, '0');
  REQUIRE(parse_double(long_num, d));
  CHECK(d == 1.0);
}

TEST_CASE("Slice 1 TDD: is_ascii_ws, percent_decode, reverse_utf8, and json object ordering",
          "[common][slice1][tdd]") {
  using namespace xsel::common;

  CHECK(is_ascii_ws(' '));
  CHECK(is_ascii_ws('\t'));
  CHECK(is_ascii_ws('\n'));
  CHECK(is_ascii_ws('\r'));
  CHECK(is_ascii_ws('\f'));
  CHECK(is_ascii_ws('\v'));
  CHECK_FALSE(is_ascii_ws('a'));
  CHECK_FALSE(is_ascii_ws('\0'));

  CHECK(percent_decode("", false).empty());
  CHECK(percent_decode("hello%20world+1%2B2%ZZ%2", false) ==
        "hello world+1+2%ZZ%2");
  CHECK(percent_decode("hello+world%21", true) == "hello world!");
  CHECK(percent_decode("%C3%A9", false) == "\xC3\xA9");

  CHECK(reverse_utf8("").empty());
  CHECK(reverse_utf8("x") == "x");
  CHECK(reverse_utf8("a\xF0\x9F\x98\x80z") == "z\xF0\x9F\x98\x80" "a");
  // Stray continuation byte after valid 2-byte sequence
  CHECK(reverse_utf8("\xC3\xA9\x80") == "\x80\xC3\xA9");
  // Truncated 3-byte sequence at EOF
  CHECK(reverse_utf8("a\xE2\x82") == "\xE2\x82" "a");

  const jsoncons::json j1 = jsoncons::json::parse(R"({"b":{"y":2,"x":1},"a":[3,4]})");
  const jsoncons::json j2 = jsoncons::json::parse(R"({"a":[3,4],"b":{"x":1,"y":2}})");
  CHECK(canonical_json_key(j1) == canonical_json_key(j2));
  CHECK(compare_json(j1, j2) == 0);
  const jsoncons::json j3 = jsoncons::json::parse(R"({"a":[3,4],"b":{"x":1,"y":3}})");
  CHECK(compare_json(j1, j3) < 0);
}


TEST_CASE("Expanded TDD: common utf8, hex, percent, aes128, and compare_json edge cases",
          "[common][tdd][edge]") {
  using namespace xsel::common;

  // parse_double boundaries
  double d = 0.0;
  CHECK(parse_double("-12.5", d));
  CHECK(d == -12.5);
  CHECK(parse_double("1e-308", d));
  CHECK(d > 0.0);
  CHECK_FALSE(parse_double("+12.5", d)); // leading '+' rejected
  CHECK_FALSE(parse_double("1e400", d)); // overflow to inf rejected
  CHECK_FALSE(parse_double("  12.5", d));
  CHECK_FALSE(parse_double("12.5 ", d));
  CHECK_FALSE(parse_double("", d));

  // hex_decode / hex_encode with mixed case and embedded NULs
  std::string decoded;
  CHECK(hex_decode("00ffA5", decoded));
  CHECK(decoded == std::string("\x00\xFF\xA5", 3));
  CHECK(hex_decode("0x00FFa5", decoded, true));
  CHECK(decoded == std::string("\x00\xFF\xA5", 3));
  CHECK_FALSE(hex_decode("0x", decoded));
  CHECK_FALSE(hex_decode("abc", decoded)); // odd length

  // reverse_utf8 with combining marks and 4-byte emoji
  CHECK(reverse_utf8("e\xCC\x81") == "\xCC\x81" "e"); // codepoint reversal
  CHECK(reverse_utf8("\xF0\x9F\x9A\x80\xF0\x9F\x8C\x9F") ==
        "\xF0\x9F\x8C\x9F\xF0\x9F\x9A\x80");

  // percent_decode edge cases
  CHECK(percent_decode("%", false) == "%");
  CHECK(percent_decode("%2", false) == "%2");
  CHECK(percent_decode("%00a", false) == std::string("\x00" "a", 2));
  CHECK(percent_decode("a+b%2Bb", false) == "a+b+b");
  CHECK(percent_decode("a+b%2Bb", true) == "a b+b");

  // aes128_cbc_decrypt invalid ciphertext length and empty ciphertext
  std::array<uint8_t, 16> key16{};
  std::array<uint8_t, 16> iv16{};
  key16.fill(0x01);
  CHECK_THROWS_AS(aes128_cbc_decrypt("not16bytes", key16, iv16, false),
                  std::runtime_error);
  CHECK_THROWS_AS(aes128_cbc_decrypt(std::string(16, '\x00'), key16, iv16, true),
                  std::runtime_error); // invalid PKCS#7 padding
  CHECK(aes128_cbc_decrypt("", key16, iv16, true).empty());
  CHECK_THROWS_AS(parse_hex_16("short", "key"), std::invalid_argument);

  // compare_json int64 min/max & nested structures
  const jsoncons::json jmin(std::numeric_limits<int64_t>::min());
  const jsoncons::json jmax(std::numeric_limits<int64_t>::max());
  const jsoncons::json umax(std::numeric_limits<uint64_t>::max());
  CHECK(compare_json(jmin, jmax) < 0);
  CHECK(compare_json(jmax, umax) < 0);
  CHECK(compare_json(jsoncons::json::array({1, 2}),
                     jsoncons::json::array({1, 2, 0})) < 0);
}
