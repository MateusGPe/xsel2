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

TEST_CASE("json_utils full branch coverage for numeric comparisons, escaping, and unique key search",
          "[common][json_utils][branch]") {
  using namespace xsel::common;

  // Escape newline in canonical_json_key object keys
  jsoncons::json nl_obj = jsoncons::json::object();
  nl_obj["line1\nline2"] = 1;
  CHECK(canonical_json_key(nl_obj) == R"({"line1\nline2":1})");

  const jsoncons::json nan_j(std::numeric_limits<double>::quiet_NaN());

  // compare_int_uint: use > INT64_MAX so jsoncons stores uint64_t storage tag
  const uint64_t big_u1 = (uint64_t{1} << 63) + 10ULL;
  const uint64_t big_u2 = (uint64_t{1} << 63) + 20ULL;
  const jsoncons::json ju1(big_u1);
  const jsoncons::json ju2(big_u2);
  REQUIRE(ju1.is_uint64());
  CHECK(compare_json(jsoncons::json(int64_t{5}), ju1) < 0);
  CHECK(compare_json(ju1, jsoncons::json(int64_t{5})) > 0);
  CHECK(compare_json(jsoncons::json(int64_t{-1}), ju1) < 0);
  CHECK(compare_json(ju1, jsoncons::json(int64_t{-1})) > 0);
  CHECK(compare_json(ju1, ju1) == 0);
  CHECK(compare_json(ju1, ju2) < 0);
  CHECK(compare_json(ju2, ju1) > 0);
  // compare_uint_double with genuine uint64 storage
  CHECK(compare_json(ju1, nan_j) < 0);
  CHECK(compare_json(nan_j, ju1) > 0);
  CHECK(compare_json(ju1, jsoncons::json(-0.5)) > 0);
  CHECK(compare_json(ju1, jsoncons::json(1e20)) < 0);
  const uint64_t exact_pow2_63 = uint64_t{1} << 63;
  const jsoncons::json jpow2_63(exact_pow2_63);
  CHECK(compare_json(jpow2_63, jsoncons::json(9223372036854775808.0)) == 0);
  CHECK(compare_json(jpow2_63, jsoncons::json(9223372036854777856.0)) < 0);
  CHECK(compare_json(ju1, jsoncons::json(9223372036854775808.0)) > 0);
  CHECK(compare_json(jsoncons::json(9223372036854775808.0), jpow2_63) == 0);
  CHECK(compare_json(jsoncons::json(9223372036854777856.0), jpow2_63) > 0);
  CHECK(compare_json(jsoncons::json(uint64_t{5}, jsoncons::semantic_tag::none),
                     jsoncons::json(5.5)) < 0);

  // compare_int_double: NaN, < -2^63, == -2^63 with i != INT64_MIN, >= 2^63, frac < 0, frac == 0
  CHECK(compare_json(jsoncons::json(int64_t{0}), nan_j) < 0);
  CHECK(compare_json(nan_j, jsoncons::json(int64_t{0})) > 0);
  CHECK(compare_json(jsoncons::json(int64_t{0}), jsoncons::json(-1e20)) > 0);
  CHECK(compare_json(jsoncons::json(int64_t{0}), jsoncons::json(-9223372036854775808.0)) > 0);
  CHECK(compare_json(jsoncons::json(int64_t{5}), jsoncons::json(5.0)) == 0);
  CHECK(compare_json(jsoncons::json(int64_t{5}), jsoncons::json(4.0)) > 0);
  CHECK(compare_json(jsoncons::json(int64_t{-5}), jsoncons::json(-5.5)) > 0);

  // compare_uint_double: NaN, < 0, >= 2^64, u < du, u > du, frac > 0, frac == 0
  CHECK(compare_json(jsoncons::json(uint64_t{5}), nan_j) < 0);
  CHECK(compare_json(nan_j, jsoncons::json(uint64_t{5})) > 0);
  CHECK(compare_json(jsoncons::json(uint64_t{5}), jsoncons::json(-0.5)) > 0);
  CHECK(compare_json(jsoncons::json(uint64_t{5}), jsoncons::json(1e20)) < 0);
  CHECK(compare_json(jsoncons::json(uint64_t{5}), jsoncons::json(6.0)) < 0);
  CHECK(compare_json(jsoncons::json(uint64_t{6}), jsoncons::json(5.0)) > 0);
  CHECK(compare_json(jsoncons::json(uint64_t{5}), jsoncons::json(5.5)) < 0);
  CHECK(compare_json(jsoncons::json(uint64_t{5}), jsoncons::json(5.0)) == 0);
  // Reverse: double vs uint64
  CHECK(compare_json(jsoncons::json(5.5), jsoncons::json(uint64_t{5})) > 0);
  CHECK(compare_json(jsoncons::json(5.0), jsoncons::json(uint64_t{5})) == 0);

  // double vs double: NaN vs finite, finite vs NaN, equal
  CHECK(compare_json(jsoncons::json(1.5), nan_j) < 0);
  CHECK(compare_json(nan_j, jsoncons::json(1.5)) > 0);
  CHECK(compare_json(jsoncons::json(1.5), jsoncons::json(1.5)) == 0);

  // compare_json object key ordering (lhs key < rhs key and lhs key > rhs key)
  const auto o_ab = jsoncons::json::parse(R"({"a":1})");
  const auto o_bc = jsoncons::json::parse(R"({"b":1})");
  CHECK(compare_json(o_ab, o_bc) < 0);
  CHECK(compare_json(o_bc, o_ab) > 0);
  CHECK(compare_json(jsoncons::json::parse(R"({"a":1,"b":2})"), o_ab) > 0);
  CHECK(compare_json(jsoncons::json::parse("[1,2]"), jsoncons::json::parse("[1]")) > 0);
  CHECK(compare_json(jsoncons::json("z"), jsoncons::json("a")) > 0);
  CHECK(compare_json(jsoncons::json("a"), jsoncons::json("a")) == 0);
  CHECK(compare_json(jsoncons::json(true), jsoncons::json(true)) == 0);

  // next_unique_key binary search path (requires k, k_0 .. k_16 colliding)
  jsoncons::json many = jsoncons::json::object();
  many["k"] = 0;
  for (int i = 0; i <= 18; ++i) {
    many["k_" + std::to_string(i)] = i;
  }
  CHECK(next_unique_key(many, "k") == "k_19");
  // Also test gap inside binary search range (k_0..k_16 present, k_12 missing -> k_12)
  many.erase("k_12");
  CHECK(next_unique_key(many, "k") == "k_12");
}
