#include "digger/digger.hpp"
#include "digger/scalar_parser.hpp"
#include "digger/tokenizer.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>

TEST_CASE("digger parses typed scalars from unquoted tokens", "[digger]") {
  const auto result = digger::parse_object(R"({
    count: 42,
    neg: -7,
    big: 9223372036854775807,
    ubig: 18446744073709551615,
    pi: 3.14159,
    neg_float: -0.5,
    leading_dot: .25,
    sci_pos: 1e+5,
    sci_neg: 2.5e-2,
    ok: true,
    disabled: false,
    empty: null,
    missing: undefined,
    quoted_num: "42",
    quoted_bool: 'true',
    label: "hello world"
  })");

  REQUIRE(result.is_object());
  CHECK(result["count"].is_int64());
  CHECK(result["count"].as<int64_t>() == 42);
  CHECK(result["neg"].as<int64_t>() == -7);
  CHECK(result["big"].as<int64_t>() == INT64_MAX);
  CHECK(result["ubig"].is_uint64());
  CHECK(result["ubig"].as<uint64_t>() == UINT64_MAX);

  CHECK(result["pi"].is_double());
  CHECK(result["pi"].as<double>() == Catch::Approx(3.14159));
  CHECK(result["neg_float"].as<double>() == Catch::Approx(-0.5));
  CHECK(result["leading_dot"].as<double>() == Catch::Approx(0.25));
  CHECK(result["sci_pos"].as<double>() == Catch::Approx(100000.0));
  CHECK(result["sci_neg"].as<double>() == Catch::Approx(0.025));

  CHECK(result["ok"].is_bool());
  CHECK(result["ok"].as<bool>() == true);
  CHECK(result["disabled"].is_bool());
  CHECK(result["disabled"].as<bool>() == false);

  CHECK(result["empty"].is_null());
  CHECK(result["missing"].is_null());

  CHECK(result["quoted_num"].is_string());
  CHECK(result["quoted_num"].as<std::string>() == "42");
  CHECK(result["quoted_bool"].is_string());
  CHECK(result["quoted_bool"].as<std::string>() == "true");
  CHECK(result["label"].as<std::string>() == "hello world");
}

TEST_CASE("digger handles JS comments, string concat, and JSON.parse", "[digger]") {
  const auto result = digger::parse_object(R"(
    const cfg = {
      // single-line comment
      title: "Hello " + "World",
      /* multi-line
         comment */
      nested: JSON.parse('{"items": [1, 2.5, true, null]}'),
      wrapped: ("ok")
    };
  )", true);

  REQUIRE(result.is_object());
  REQUIRE(result.contains("cfg"));
  const auto &cfg = result["cfg"];
  CHECK(cfg["title"].as<std::string>() == "Hello World");
  CHECK(cfg["wrapped"].as<std::string>() == "ok");
  REQUIRE(cfg["nested"]["items"].is_array());
  CHECK(cfg["nested"]["items"][0].as<int64_t>() == 1);
  CHECK(cfg["nested"]["items"][1].as<double>() == Catch::Approx(2.5));
  CHECK(cfg["nested"]["items"][2].as<bool>() == true);
  CHECK(cfg["nested"]["items"][3].is_null());
}

TEST_CASE("digger enforces MAX_PARSE_DEPTH without stack overflow", "[digger]") {
  std::string deep;
  deep.reserve(4000);
  for (int i = 0; i < 700; ++i) {
    deep += "{a:";
  }
  deep += "1";
  for (int i = 0; i < 700; ++i) {
    deep += "}";
  }
  const auto result = digger::parse_object(deep, true);
  REQUIRE(result.is_object());
  REQUIRE(result.contains("a"));
  int depth_seen = 0;
  const jsoncons::json *cur = &result;
  while (cur->is_object() && cur->contains("a")) {
    cur = &(*cur)["a"];
    ++depth_seen;
  }
  CHECK(depth_seen > 100);
  CHECK(depth_seen <= static_cast<int>(digger::MAX_PARSE_DEPTH) + 5);
}

TEST_CASE("digger TokenParser decodes escapes, template literals, and keywords",
          "[digger]") {
  const auto result = digger::parse_object(R"(
    let data = {
      hex: "\x41\x42",
      uni: "\u00E9",
      emoji: "\uD83D\uDE00",
      braced: "\u{1F680}",
      tmpl: `line1\nline2`,
      async: true,
      nested: [1, 2, ()]
    };
  )", true);

  REQUIRE(result.is_object());
  REQUIRE(result.contains("data"));
  const auto &d = result["data"];
  CHECK(d["hex"].as<std::string>() == "AB");
  CHECK(d["uni"].as<std::string>() == "\xC3\xA9");
  CHECK(d["emoji"].as<std::string>() == "\xF0\x9F\x98\x80");
  CHECK(d["braced"].as<std::string>() == "\xF0\x9F\x9A\x80");
  CHECK(d["tmpl"].as<std::string>() == "line1 line2");
  REQUIRE(d.contains("async"));
  CHECK(d["async"].as<bool>() == true);
  CHECK(d["nested"].is_array());
  CHECK(d["nested"].size() == 2);
}

TEST_CASE("digger parse_object_into merges into existing container",
          "[digger]") {
  jsoncons::json out = jsoncons::json::object();
  out["existing"] = "keep";
  digger::parse_object_into(R"({added: 99})", out, true);
  CHECK(out["existing"].as<std::string>() == "keep");
  CHECK(out["added"].as<int64_t>() == 99);
}

TEST_CASE("digger handles malformed numbers, empty inputs, and unbalanced brackets",
          "[digger][edge]") {
  CHECK(digger::parse_object("", true).is_null());
  CHECK(digger::parse_object("   // only comment\n/* block */", true).is_null());

  const auto nums = digger::parse_object(
      R"({dot: .5, negdot: -.25, huge: 1e999, valid: 42})", true);
  REQUIRE(nums.is_object());
  CHECK(nums["dot"].as<double>() == Catch::Approx(0.5));
  CHECK(nums["negdot"].as<double>() == Catch::Approx(-0.25));
  CHECK(nums["huge"].is_string());
  CHECK(nums["valid"].as<int64_t>() == 42);

  // Unbalanced closing bracket at root should not crash
  const auto unbal = digger::parse_object("} ] {a: 1}", true);
  CHECK(unbal.is_null());

  // Surrogate codepoints in \u{...} or unpaired \uD800 produce valid UTF-8 (U+FFFD)
  const auto sur = digger::parse_object(R"({a: "\u{D800}", b: "\uD800"})", true);
  REQUIRE(sur.is_object());
  CHECK(sur["a"].as<std::string>() == "\xEF\xBF\xBD");
  CHECK(sur["b"].as<std::string>() == "\xEF\xBF\xBD");
}

TEST_CASE("digger handles integer boundaries, overflows, and duplicate keys",
          "[digger][edge]") {
  const auto res = digger::parse_object(R"({
    imin: -9223372036854775808,
    umax: 18446744073709551615,
    over_u64: 99999999999999999999999999999,
    k: 1,
    k: 2,
    k_0: 3
  })", true);
  REQUIRE(res.is_object());
  CHECK(res["imin"].is_int64());
  CHECK(res["imin"].as<int64_t>() == INT64_MIN);
  CHECK(res["umax"].is_uint64());
  CHECK(res["umax"].as<uint64_t>() == UINT64_MAX);
  CHECK(res["over_u64"].is_double());
  CHECK(res["k"].as<int64_t>() == 1);
  CHECK(res["k_0"].as<int64_t>() == 2);
  CHECK(res["k_0_0"].as<int64_t>() == 3);
}

TEST_CASE("digger handles unterminated strings, comments, bad escapes, and top-level arrays",
          "[digger][edge]") {
  const auto unterm_str = digger::parse_object(R"({a: "unterminated)", true);
  REQUIRE(unterm_str.is_object());
  CHECK(unterm_str["a"].as<std::string>() == "unterminated");

  const auto unterm_tmpl = digger::parse_object("{a: `unterminated", true);
  REQUIRE(unterm_tmpl.is_object());
  CHECK(unterm_tmpl["a"].as<std::string>() == "unterminated");

  const auto unterm_cmt = digger::parse_object("{a: 1 /* unterminated", true);
  REQUIRE(unterm_cmt.is_object());
  CHECK(unterm_cmt["a"].as<int64_t>() == 1);

  const auto bad_esc = digger::parse_object(
      R"({x: "\xZZ", u: "\u123", b: "\u{ZZZZ}", hi: "\u{110000}"})", true);
  REQUIRE(bad_esc.is_object());
  CHECK(bad_esc["hi"].as<std::string>() == "\xEF\xBF\xBD");

  const auto arr = digger::parse_object("[1, 2, {a: 3,},]", true);
  REQUIRE(arr.is_array());
  REQUIRE(arr.size() == 3);
  CHECK(arr[2]["a"].as<int64_t>() == 3);
}

TEST_CASE("Hardening: digger does not execute quoted 'JSON.parse' and allows leading zeros in \\u{...}",
          "[digger][hardening]") {
  const auto quoted = digger::parse_object(R"(["JSON.parse", "{\"a\": 1}"])", true);
  REQUIRE(quoted.is_array());
  REQUIRE(quoted.size() == 2);
  CHECK(quoted[0].is_string());
  CHECK(quoted[0].as<std::string>() == "JSON.parse");
  CHECK(quoted[1].is_string());
  CHECK(quoted[1].as<std::string>() == R"({"a": 1})");

  const auto leading_zeros =
      digger::parse_object(R"({a: "\u{00000041}", huge: "\u{999999999}"})", true);
  REQUIRE(leading_zeros.is_object());
  CHECK(leading_zeros["a"].as<std::string>() == "A");
  CHECK(leading_zeros["huge"].as<std::string>() == "\xEF\xBF\xBD");
}

TEST_CASE("digger parses an embedded <script> assignment with concatenated literals",
          "[digger][edge]") {
  const auto res = digger::parse_object(R"(
    window.__DATA__ = {
      name: "a" + 'b' + `c`,
      parts: ["x" + "y", "z"],
      n: 1 + 2
    };
  )", true);
  REQUIRE(res.is_object());
  // Dotted assignment targets are kept verbatim as the key.
  REQUIRE(res.contains("window.__DATA__"));
  const auto &d = res["window.__DATA__"];
  CHECK(d["name"].as<std::string>() == "abc");
  REQUIRE(d["parts"].is_array());
  CHECK(d["parts"][0].as<std::string>() == "xy");
  CHECK(d["parts"][1].as<std::string>() == "z");
  CHECK(d["n"].as<int64_t>() == 1); // arithmetic is not evaluated; first operand wins
}

TEST_CASE("digger recovers truncated nested objects and arrays", "[digger][edge]") {
  const auto res = digger::parse_object("{a: {b: [1, 2, {c: 3", true);
  REQUIRE(res.is_object());
  REQUIRE(res["a"].is_object());
  REQUIRE(res["a"]["b"].is_array());
  CHECK(res["a"]["b"][0].as<int64_t>() == 1);
  CHECK(res["a"]["b"][1].as<int64_t>() == 2);
  CHECK(res["a"]["b"][2]["c"].as<int64_t>() == 3);
}

TEST_CASE("digger keeps quoted keys, trailing commas, and string-wrapped comment markers",
          "[digger][edge]") {
  const auto res = digger::parse_object(
      R"({"url": "http://x.test/a//b", 'k': "/* not a comment */", n: 1,})", true);
  REQUIRE(res.is_object());
  CHECK(res["url"].as<std::string>() == "http://x.test/a//b");
  CHECK(res["k"].as<std::string>() == "/* not a comment */");
  CHECK(res["n"].as<int64_t>() == 1);
}

TEST_CASE("digger scalar edge cases: lone signs are dropped and zero is typed",
          "[digger][edge]") {
  const auto res = digger::parse_object(R"({b: -, d: 0, e: -0, g: 7})", true);
  REQUIRE(res.is_object());
  CHECK_FALSE(res.contains("b"));
  CHECK(res["d"].is_int64());
  CHECK(res["d"].as<int64_t>() == 0);
  CHECK(res["e"].is_int64());
  CHECK(res["e"].as<int64_t>() == 0);
  CHECK(res["g"].as<int64_t>() == 7);
}

TEST_CASE("digger malformed numeric tokens are emitted as strings and keep valid siblings",
          "[digger][edge]") {
  const auto res = digger::parse_object(R"({a: 1e, c: 1.2.3, f: 12abc, ok: "yes"})", true);
  REQUIRE(res.is_object());
  CHECK(res["a"].as<std::string>() == "1e");
  CHECK(res["c"].as<std::string>() == "1.2.3");
  CHECK(res["f"].as<std::string>() == "12abc");
  CHECK(res["ok"].as<std::string>() == "yes");
}

TEST_CASE("digger handles deeply nested arrays beyond MAX_PARSE_DEPTH without crashing",
          "[digger][edge]") {
  const std::string deep = std::string(5000, '[') + "1" + std::string(5000, ']');
  CHECK_NOTHROW((void)digger::parse_object(deep, true));
}

TEST_CASE("digger parse_object with simplify=false and TokenParser direct API",
          "[digger][tokenizer]") {
  // simplify=false disables +, (...), and JSON.parse expansion
  const auto raw = digger::parse_object(
      R"({a: "x" + "y", b: ("ok"), c: JSON.parse('{"d":1}')})", false);
  REQUIRE(raw.is_object());
  CHECK(raw["a"].as<std::string>() == "x");
  CHECK_FALSE(raw.contains("d"));

  digger::TokenParser parser;
  const auto tokens = parser.parse(R"(function f() { return {k: "\r\t\b\f\v\0\\\'\"`\/\z\u{}\uD83D\u0041"}; })");
  REQUIRE_FALSE(tokens.empty());
  bool found_k = false;
  for (size_t i = 0; i + 2 < tokens.size(); ++i) {
    if (tokens[i].text == "k" && tokens[i + 1].type == digger::TokenType::Operator &&
        tokens[i + 1].text == ":") {
      found_k = true;
      CHECK(tokens[i + 2].type == digger::TokenType::String);
      break;
    }
  }
  CHECK(found_k);

  // ExpectNextIdentifier: var/return/function
  const auto ret_obj = digger::parse_object(R"({a: 1, b: 2})", true);
  REQUIRE(ret_obj.is_object());
  CHECK(ret_obj["a"].as<int64_t>() == 1);

  // tokenize_and_simplify: [x]/{x} unwrap, empty containers removed, nested JSON.parse
  digger::TokenParser::token_vector simp_tokens;
  digger::tokenize_and_simplify(
      R"({keep: [9], drop_arr: [], drop_obj: {}, nested: JSON.parse('{"x": 2}')})",
      simp_tokens);
  CHECK_FALSE(simp_tokens.empty());

  // parse_object_into with existing array, ; separator, bare scalar
  jsoncons::json arr = jsoncons::json::array();
  digger::parse_object_into(R"([10, 20];)", arr, true);
  REQUIRE(arr.is_array());
  CHECK(arr.size() >= 1);
  const auto bare = digger::parse_object("42", true);
  CHECK(bare.is_object());

  // scalar_parser normalize_whitespace & parse_scalar
  CHECK(digger::detail::normalize_whitespace("   \t\n  ").empty());
  digger::Token op_tok{digger::TokenType::Operator, "+"};
  CHECK(digger::parse_scalar(op_tok).as<std::string>() == "+");
}

TEST_CASE("digger ParseDiagnostics and token cap") {
  // Normal balanced parse reports zero anomalies
  {
    jsoncons::json out = jsoncons::json::null();
    digger::ParseDiagnostics diag;
    digger::parse_object_into(R"({a: 1, b: [2, 3]})", out,
                              digger::ParseOptions{true, 0}, &diag);
    CHECK(out["a"].as<int64_t>() == 1);
    CHECK(diag.bytes_scanned == 17);
    CHECK(diag.tokens_processed > 0);
    CHECK(diag.unclosed_frames == 0);
    CHECK(diag.depth_overflows == 0);
    CHECK_FALSE(diag.token_limit_exceeded);
  }

  // Unclosed/truncated nested object reports unclosed_frames > 0
  {
    jsoncons::json out = jsoncons::json::null();
    digger::ParseDiagnostics diag;
    digger::parse_object_into(R"({a: {b: 1)", out,
                              digger::ParseOptions{true, 0}, &diag);
    CHECK(diag.unclosed_frames > 0);
    CHECK(diag.depth_overflows == 0);
  }

  // Depth bomb (> MAX_PARSE_DEPTH) reports depth_overflows > 0
  {
    std::string deep;
    for (size_t i = 0; i < digger::MAX_PARSE_DEPTH + 16; ++i) {
      deep += "[0,";
    }
    deep += "1";
    for (size_t i = 0; i < digger::MAX_PARSE_DEPTH + 16; ++i) {
      deep += "]";
    }
    jsoncons::json out = jsoncons::json::null();
    digger::ParseDiagnostics diag;
    digger::parse_object_into(deep, out, digger::ParseOptions{true, 0}, &diag);
    CHECK(diag.depth_overflows > 0);
  }

  // Depth bomb with simplify=false on single-element nesting
  {
    std::string deep;
    for (size_t i = 0; i < digger::MAX_PARSE_DEPTH + 16; ++i) {
      deep += "[";
    }
    deep += "1";
    for (size_t i = 0; i < digger::MAX_PARSE_DEPTH + 16; ++i) {
      deep += "]";
    }
    jsoncons::json out = jsoncons::json::null();
    digger::ParseDiagnostics diag;
    digger::parse_object_into(deep, out, digger::ParseOptions{false, 0}, &diag);
    CHECK(diag.depth_overflows > 0);
  }

  // Token cap discards partial output and sets token_limit_exceeded
  {
    jsoncons::json out = jsoncons::json::null();
    digger::ParseDiagnostics diag;
    digger::parse_object_into(
        R"({a: 1, b: 2, c: 3, d: 4, e: 5, f: 6})", out,
        digger::ParseOptions{true, 5}, &diag);
    CHECK(diag.token_limit_exceeded);
    CHECK(out.is_null());
  }

  // Token cap with simplify=false
  {
    jsoncons::json out = jsoncons::json::null();
    digger::ParseDiagnostics diag;
    digger::parse_object_into(
        R"({a: 1, b: 2, c: 3, d: 4})", out,
        digger::ParseOptions{false, 4}, &diag);
    CHECK(diag.token_limit_exceeded);
    CHECK(out.is_null());
  }
}

TEST_CASE("Slice 2 TDD: keyword-as-key comment/ws lookahead and leading-dot floats",
          "[digger][slice2][tdd]") {
  jsoncons::json out = jsoncons::json::null();
  digger::parse_object_into(
      "{ async /* c */ \v : true, a: .5, b: -.25, c: .125 }", out,
      digger::ParseOptions{false, 0}, nullptr);
  REQUIRE(out.is_object());
  CHECK(out["async"].as<bool>() == true);
  CHECK(out["a"].as<double>() == Catch::Approx(0.5));
  CHECK(out["b"].as<double>() == Catch::Approx(-0.25));
  CHECK(out["c"].as<double>() == Catch::Approx(0.125));
}


TEST_CASE("Expanded TDD: digger regex decoys, nested template literals, surrogates, and token cap",
          "[digger][tdd][edge]") {
  // Regex literal containing braces and // should not break object parsing
  {
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into(
        R"({ re: /https?:\/\/[a-z]{2,5}/gi, ok: true })", out,
        digger::ParseOptions{false, 0}, nullptr);
    REQUIRE(out.is_object());
    CHECK(out["ok"].as<bool>() == true);
  }

  // Template literal with ${...} and unicode escapes including U+10FFFF
  {
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into(
        R"({ msg: `hello ${name}`, hi: "\u{10FFFF}", pair: "\uD83D\uDE00" })",
        out, digger::ParseOptions{false, 0}, nullptr);
    REQUIRE(out.is_object());
    CHECK(out["msg"].is_string());
    CHECK(out["hi"].as<std::string>() == "\xF4\x8F\xBF\xBF");
    CHECK(out["pair"].as<std::string>() == "\xF0\x9F\x98\x80");
  }

  // Exact token cap boundary
  {
    digger::ParseDiagnostics diag;
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into("{ a: 1, b: 2 }", out,
                              digger::ParseOptions{false, 100}, &diag);
    CHECK_FALSE(diag.token_limit_exceeded);
    REQUIRE(out.is_object());
    CHECK(out["a"].as<int>() == 1);
    CHECK(out["b"].as<int>() == 2);
  }
}

TEST_CASE("digger scalar_parser, diagnostics, overflow, and tokenizer edge branches",
          "[digger][branch]") {
  // normalize_whitespace with whitespace-only string
  CHECK(digger::detail::normalize_whitespace("   \t\r\n  ").empty());
  CHECK(digger::detail::normalize_whitespace("  a\t\n  b  ") == "a b");

  // parse_number_literal empty & >64-byte leading-dot floats (heap buffer path)
  CHECK(digger::detail::parse_number_literal("").as<std::string>().empty());
  const std::string long_pos_dot = "." + std::string(70, '5');
  const auto jp = digger::detail::parse_number_literal(long_pos_dot);
  REQUIRE(jp.is_double());
  CHECK(jp.as<double>() == Catch::Approx(0.5555555555555556));

  const std::string long_neg_dot = "-." + std::string(70, '2');
  const auto jn = digger::detail::parse_number_literal(long_neg_dot);
  REQUIRE(jn.is_double());
  CHECK(jn.as<double>() == Catch::Approx(-0.2222222222222222));

  // Invalid leading-dot float falls back to string
  CHECK(digger::detail::parse_number_literal(".abc").is_string());

  // Unquoted scalar at top level with missing key & extra unclosed frames
  {
    digger::ParseDiagnostics diag;
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into("{ a: { b: 1", out,
                              digger::ParseOptions{false, 0}, &diag);
    CHECK(diag.unclosed_frames >= 1);
    REQUIRE(out.is_object());
    CHECK(out["a"]["b"].as<int>() == 1);
  }

  // Missing pending_key inside nested object triggers depth overflow recovery
  {
    digger::ParseDiagnostics diag;
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into("{ a: { { ignored: 1 }, keep: 2 } }", out,
                              digger::ParseOptions{false, 0}, &diag);
    CHECK(diag.depth_overflows >= 1);
  }

  // Deeply nested structures exceeding MAX_PARSE_DEPTH
  {
    std::string deep;
    for (size_t i = 0; i < digger::MAX_PARSE_DEPTH + 10; ++i) {
      deep += "[";
    }
    deep += "42";
    for (size_t i = 0; i < digger::MAX_PARSE_DEPTH + 10; ++i) {
      deep += "]";
    }
    digger::ParseDiagnostics diag;
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into(deep, out, digger::ParseOptions{false, 0}, &diag);
    CHECK(diag.depth_overflows >= 1);
  }

  // Recursive JSON.parse exceeding MAX_PARSE_DEPTH in simplify mode
  {
    std::string nested = R"({"ok":1})";
    for (size_t i = 0; i < digger::MAX_PARSE_DEPTH + 4; ++i) {
      std::string escaped;
      for (char c : nested) {
        if (c == '\\' || c == '"') {
          escaped.push_back('\\');
        }
        escaped.push_back(c);
      }
      nested = "JSON.parse(\"" + escaped + "\")";
      if (nested.size() > 16384) {
        break;
      }
    }
    digger::ParseDiagnostics diag;
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into(nested, out, digger::ParseOptions{true, 0}, &diag);
    CHECK(diag.bytes_scanned == nested.size());
  }

  // String escape edge cases: trailing backslash, invalid \uXXXX, invalid \u{...},
  // overflow \u{99999999}, lone high surrogate, invalid \xZZ
  {
    digger::TokenParser parser;
    auto toks = parser.parse(R"("\xZZ" "\uZZZZ" "\u{ZZ}" "\u{99999999}" "\uD800" "\u{41")");
    REQUIRE(toks.size() == 6);
    CHECK(toks[0].text == "xZZ");
    CHECK(toks[1].text == "uZZZZ");
    CHECK(toks[2].text == "u{ZZ}");
    CHECK(toks[3].text == "\xEF\xBF\xBD"); // replacement char for out-of-range
    CHECK(toks[4].text == "\xEF\xBF\xBD"); // replacement char for lone surrogate
    CHECK(toks[5].text == "u{41");         // unterminated brace escape
  }

  // Unterminated string ending with backslash
  {
    digger::TokenParser parser;
    auto toks = parser.parse("\"abc\\");
    REQUIRE(toks.size() == 1);
    CHECK(toks[0].text == "abc\\");
  }

  // Token limit hit during simplify=true
  {
    digger::ParseDiagnostics diag;
    jsoncons::json out = jsoncons::json::null();
    digger::parse_object_into("{ a: 1, b: 2, c: 3, d: 4 }", out,
                              digger::ParseOptions{true, 5}, &diag);
    CHECK(diag.token_limit_exceeded);
    CHECK(out.is_null());
  }

  // Mismatched brackets in simplify mode
  {
    digger::TokenParser::token_vector st;
    digger::SimplifyState state;
    digger::tokenize_and_simplify("([1}])", st, 0, &state);
    CHECK_FALSE(st.empty());
  }

  // Unterminated block comment
  {
    digger::TokenParser parser;
    auto toks = parser.parse("a /* unterminated");
    REQUIRE(toks.size() == 1);
    CHECK(toks[0].text == "a");
  }

  // parse_object wrapper + array with nested object + orphan scalar after '='
  {
    auto arr = digger::parse_object("[{ x: 1 }, { y: 2 }]");
    REQUIRE(arr.is_array());
    REQUIRE(arr.size() == 2);
    CHECK(arr[0]["x"].as<int>() == 1);
    CHECK(arr[1]["y"].as<int>() == 2);

    auto orphan = digger::parse_object("{ = 42 }");
    REQUIRE(orphan.is_object());
    CHECK(orphan["_value"].as<int>() == 42);
  }
}
