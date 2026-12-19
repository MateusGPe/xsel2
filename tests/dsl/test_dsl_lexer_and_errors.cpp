#include "scraper/dsl_parser.hpp"
#include "scraper/dsl/value.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

TEST_CASE("DslParser reports syntax, method, and file errors", "[dsl]") {
  scraper::dsl::DslParser parser;

  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().unknown_method();)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("unterminated);)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().rename_keys(["only_one"]);)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse_file("/nonexistent/path/to/scrapers.dsl"),
                  std::runtime_error);
}

TEST_CASE("DslParser rejects invalid kwargs and undefined interpolation variables",
          "[dsl][sugar]") {
  scraper::dsl::DslParser parser;
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("h1", key="a", "b");)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("h1", key="a", key="b");)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("${missing_var}");)"),
                  std::runtime_error);
}

TEST_CASE("DslValue guards against non-finite/out-of-range doubles and invalid coercions",
          "[dsl][value][edge]") {
  using scraper::dsl::DslValue;
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::numeric_limits<double>::quiet_NaN())),
                  std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::numeric_limits<double>::infinity())),
                  std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(1e20)), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(-1e20)), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::string("12x"))), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::string(""))), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::string("99999999999999999999"))),
                  std::runtime_error);

  CHECK_THROWS_AS(scraper::dsl::as_bool(DslValue(std::string("maybe"))), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_non_negative_size(DslValue(-1), "nth"),
                  std::runtime_error);
}

TEST_CASE("DslParser rejects malformed syntax, interpolation errors, and excessive depth",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;

  // Unterminated string & trailing backslash
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("h1") { text -> "unterminated };)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse("s = Scraper() | $(\"h1\\"), std::runtime_error);

  // Unknown character
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("h1") ~ text;)"),
                  std::runtime_error);

  // Duplicate keyword arg & positional after keyword
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | set(key="a", key="b") };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | replace(old="a", "b") };)"),
      std::runtime_error);

  // Interpolation errors & escaped \$
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text -> "${missing}" };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text -> "${unterm" };)"),
      std::runtime_error);
  const auto escaped = parser.parse(
      R"(s = Scraper() | $("h1") { text -> "\${literal}" };)");
  REQUIRE(escaped.contains("s"));

  // Non-finite float literal & unknown step
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | fuzzy_filter("a", threshold=1e999) };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | nonexistent_step() };)"),
      std::runtime_error);

  // Excessive nesting depth
  std::string deep = "s = Scraper() | $(\"h1\") { text | filter(";
  for (int i = 0; i < 80; ++i) deep += "[";
  deep += "\"a\"";
  for (int i = 0; i < 80; ++i) deep += "]";
  deep += ") };";
  CHECK_THROWS_AS(parser.parse(deep), std::runtime_error);
}

TEST_CASE("Hardening: DSL scientific notation and strict argument validation",
          "[dsl][hardening]") {
  scraper::dsl::DslParser parser;

  // Scientific notation floats work and overflowing exponents throw
  auto sci = parser.parse(
      R"(s = Scraper() | $("li") { find_all("span", text) | fuzzy_filter("Apple", threshold=1.5e-1) -> "m" };)");
  REQUIRE(sci.contains("s"));
  const auto sci_res = sci.at("s").scrape_from_string("<li><span>Apple</span></li>");
  CHECK(sci_res["m"].as<std::string>() == "Apple");

  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | fuzzy_filter("a", threshold=1e999) };)"),
      std::runtime_error);

  // Reject unknown keyword args, extra positional args, duplicate positional+kwarg, and bad cast_keys types
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | fuzzy_filter("a", bogus=1) };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | trim("extra") };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | select("h1", selector="h2") { text -> "t" };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text -> "a" } | cast_keys({a: 123});)"),
      std::runtime_error);
}

TEST_CASE("Lexer tokenizes literals, tracks positions, and reports bad input",
          "[dsl][lexer][edge]") {
  using scraper::dsl::Lexer;
  using scraper::dsl::Token;
  Lexer lx("let x = 12;\n# comment\n// other\n  y := 1.5e3 -> \"s\\\"q\" /* c */ true null");
  const Token::Type expected[] = {
      Token::Type::LET,   Token::Type::IDENTIFIER, Token::Type::ASSIGN,
      Token::Type::NUMBER, Token::Type::SEMICOLON, Token::Type::IDENTIFIER,
      Token::Type::COLON_ASSIGN, Token::Type::FLOAT, Token::Type::ARROW,
      Token::Type::STRING, Token::Type::BOOL, Token::Type::NULL_LIT,
      Token::Type::END_OF_FILE};
  for (const auto want : expected) {
    const Token t = lx.next_token();
    REQUIRE(t.type == want);
    if (want == Token::Type::NUMBER) CHECK(t.value == "12");
    if (want == Token::Type::FLOAT) CHECK(t.value == "1.5e3");
    if (want == Token::Type::STRING) CHECK(t.value == "s\"q");
    if (want == Token::Type::IDENTIFIER && t.value == "y") {
      CHECK(t.line == 4);
      CHECK(t.column == 3);
    }
  }
  // EOF is sticky
  CHECK(lx.next_token().type == Token::Type::END_OF_FILE);

  Lexer unterminated("\"abc");
  CHECK_THROWS_AS((void)unterminated.next_token(), std::runtime_error);
  Lexer bad_char("`");
  CHECK_THROWS_AS((void)bad_char.next_token(), std::runtime_error);
  Lexer comment_only("/* never closed");
  CHECK_NOTHROW((void)comment_only.next_token());
  Lexer empty("");
  CHECK(empty.next_token().type == Token::Type::END_OF_FILE);
}

TEST_CASE("DslParser handles empty sources and structural errors",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;
  CHECK(parser.parse("").empty());
  CHECK(parser.parse("# only a comment\n// and another\n").empty());

  const char *bad_sources[] = {
      R"(s = Scraper(;)",                                  // unbalanced paren
      R"(s = Scraper().select("a";)",                      // unbalanced call
      R"(let = 5;)",                                       // let w/o name
      R"(let x;)",                                         // let w/o value
      R"(= Scraper();)",                                   // no name
      R"(s = Scraper().;)",                                // dangling dot
      R"(s = Scraper().select([1, 2);)",                   // unbalanced list
      R"(s = Scraper() | $("h1") { text | trim( };)",      // unbalanced in block
      R"(s = Scraper() | $("h1") { text )",                // unclosed block
  };
  for (const char *src : bad_sources) {
    INFO("source: " << src);
    CHECK_THROWS_AS(parser.parse(src), std::runtime_error);
  }
}

TEST_CASE("DslParser rejects incomplete statements and trailing junk",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;
  CHECK_NOTHROW(parser.parse(R"(s = Scraper())"));
  for (const char *bad : {R"(s = ;)",
                          R"(s = Scraper().select("a", "b") extra;)"}) {
    INFO("source: " << bad);
    CHECK_THROWS_AS(parser.parse(bad), std::runtime_error);
  }
}

TEST_CASE("DslParser parse_file reads files and rejects directories and corrupt content",
          "[dsl][edge]") {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "xsel_dsl_parse_file_test";
  fs::create_directories(dir);
  const fs::path good = dir / "good.dsl";
  const fs::path bad = dir / "bad.dsl";
  const fs::path empty = dir / "empty.dsl";
  { std::ofstream(good) << R"(t := Scraper().select("h1").text().set("title");)"; }
  { std::ofstream(bad, std::ios::binary) << std::string("s = \xFF\xFE\x00 Scraper();", 17); }
  { std::ofstream touch(empty); }

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse_file(good.string());
  REQUIRE(scrapers.contains("t"));
  const auto out = scrapers["t"].scrape_from_string("<h1>Hi</h1>");
  CHECK(out["title"].as<std::string>() == "Hi");

  CHECK(parser.parse_file(empty.string()).empty());
  CHECK_THROWS_AS(parser.parse_file(bad.string()), std::runtime_error);
  CHECK_THROWS_AS(parser.parse_file(dir.string()), std::runtime_error);

  std::error_code ec;
  fs::remove_all(dir, ec);
}

TEST_CASE("DSL step registry rejects bad arities, types, and unknown enums",
          "[dsl][registry][edge]") {
  scraper::dsl::DslParser parser;
  const char *bad_sources[] = {
      R"(s = Scraper().select();)",
      R"(s = Scraper().select(1, 2, 3, 4, 5, 6, 7, 8);)",
      R"(s = Scraper().find(".a", Value.Bogus);)",
      R"(s = Scraper().find(".a", "nope");)",
      R"(s = Scraper().first("x");)",
      R"(s = Scraper().first(-1);)",
      R"(s = Scraper().set();)",
      R"(s = Scraper().set(1);)",
      R"(s = Scraper().merge_keys("a", "b");)",
      R"(s = Scraper().regex_replace("a");)",
      R"(s = Scraper().rename_keys(["a", "b", "c"]);)",
      R"(s = Scraper().unknown_step();)",
      // Additional registry_ext & registry_core validation paths
      R"(s = Scraper().merge_query_params("not-an-object");)",
      R"(s = Scraper().set_query_param("k");)",
      R"(s = Scraper().truncate();)",
      R"(s = Scraper().truncate(-1);)",
      R"(s = Scraper().hmac_sha256();)",
      R"(s = Scraper().extract_many();)",
      R"(s = Scraper().coalesce_keys("not-an-object");)",
      R"(s = Scraper().json_pointer();)",
      R"(s = Scraper().json_merge_patch();)",
      R"(s = Scraper().json_patch();)",
      R"(s = Scraper().group_by("arr");)",
      R"(s = Scraper().query_params();)",
      R"(s = Scraper().skip_if_exists();)",
      R"(s = Scraper().abort_if_exists();)",
      R"(s = Scraper().eval_js();)",
      R"(s = Scraper().js_mock("x");)",
      R"(s = Scraper().js_mock_fn("x");)",
      R"(s = Scraper().js_mock_fetch("/api", 200, "ok", "bad-headers");)",
      R"(s = Scraper().js_spy();)",
      R"(s = Scraper().decrypt_aes128();)",
      R"(s = Scraper().eidos_extract();)",
      R"(s = Scraper().eidos_fit(labeled_seeds="bad");)",
  };
  for (const char *src : bad_sources) {
    INFO("source: " << src);
    CHECK_THROWS_AS(parser.parse(src), std::runtime_error);
  }
}

TEST_CASE("DslValue conversions, stringification, and error branches",
          "[dsl][value][branch]") {
  using scraper::dsl::DslValue;

  CHECK(DslValue(std::monostate{}).to_string() == "null");
  CHECK(DslValue(std::string("hi")).to_string() == "hi");
  CHECK(DslValue(42).to_string() == "42");
  CHECK(DslValue(3.5).to_string() == "3.5");
  CHECK(DslValue(true).to_string() == "true");
  CHECK(DslValue(false).to_string() == "false");
  CHECK(DslValue(std::string("ident"), true).to_string() == "ident");
  CHECK(DslValue(DslValue::ObjectType{}).to_string() == "<object>");
  CHECK(DslValue(std::vector<DslValue>{}).to_string() == "<list>");

  CHECK_THROWS_AS(scraper::dsl::parse_strict_int("", "ctx"), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::parse_strict_int("12x", "ctx"), std::runtime_error);
  CHECK(scraper::dsl::parse_strict_int("-7", "ctx") == -7);

  CHECK(scraper::dsl::as_str(DslValue(3.5)) == "3.5");
  CHECK(scraper::dsl::as_str(DslValue(false)) == "false");
  CHECK(scraper::dsl::as_str(DslValue(std::monostate{})) == "null");
  CHECK_THROWS_AS(scraper::dsl::as_str(DslValue(DslValue::ObjectType{})),
                  std::runtime_error);

  CHECK(scraper::dsl::as_enum_str(DslValue(std::string("asc"))) == "asc");
  CHECK(scraper::dsl::as_enum_str(DslValue(std::string("desc"), true)) == "desc");
  CHECK_THROWS_AS(scraper::dsl::as_enum_str(DslValue(1)), std::runtime_error);

  CHECK(scraper::dsl::as_bool(DslValue(1)) == true);
  CHECK(scraper::dsl::as_bool(DslValue(0)) == false);
  CHECK(scraper::dsl::as_bool(DslValue(std::string("true"))) == true);
  CHECK(scraper::dsl::as_bool(DslValue(std::string("false"))) == false);
  CHECK_THROWS_AS(scraper::dsl::as_bool(DslValue(std::string("yes"))),
                  std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_bool(DslValue(std::monostate{})), std::runtime_error);

  CHECK(scraper::dsl::as_int(DslValue(12.0)) == 12);
  CHECK(scraper::dsl::as_int(DslValue(std::string("99"))) == 99);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(1e30)), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(true)), std::runtime_error);
  CHECK_THROWS_AS(
      scraper::dsl::as_non_negative_size(DslValue(-1), "fn"),
      std::runtime_error);
  CHECK_THROWS_AS(
      scraper::dsl::dsl_value_to_json(DslValue(std::string("u"), true)),
      std::runtime_error);
  CHECK(scraper::dsl::dsl_value_to_json(DslValue(3.5)).as<double>() == 3.5);
  CHECK(scraper::dsl::dsl_value_to_json(DslValue(true)).as<bool>() == true);
  CHECK(scraper::dsl::dsl_value_to_json(DslValue(std::monostate{})).is_null());
}

TEST_CASE("DslParser rejects undefined variables and keeps variables per parser",
          "[dsl][edge]") {
  scraper::dsl::DslParser defined;
  auto first = defined.parse(R"(let a = "h1"; s := Scraper().select(a).text().set("t");)");
  REQUIRE(first.contains("s"));
  const auto ok = first.at("s").scrape_from_string("<h1>x</h1>");
  REQUIRE(ok.contains("t"));
  CHECK(ok["t"].as<std::string>() == "x");

  // A fresh parser has no variable `a`; using `a` must throw instead of silently matching nothing.
  scraper::dsl::DslParser fresh;
  CHECK_THROWS_AS(fresh.parse(R"(s := Scraper().select(a).text().set("t");)"),
                  std::runtime_error);
}

TEST_CASE("DslParser Value enum spellings, argument validation, and depth limit",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;
  const std::string html = "<html><body><h1>Hello<span>Sub</span></h1></body></html>";

  SECTION("Value enum spellings") {
    for (const char *sp : {"Value.Text", "Text", "text"}) {
      auto s = parser.parse(std::string("s = Scraper().select('h1').find('h1', ") + sp + ").set('t')");
      CHECK(s.at("s").scrape_from_string(html)["t"].as<std::string>() == "HelloSub");
    }
    for (const char *sp : {"Value.OwnText", "OwnText", "own_text"}) {
      auto s = parser.parse(std::string("s = Scraper().select('h1').find('h1', ") + sp + ").set('t')");
      CHECK(s.at("s").scrape_from_string(html)["t"].as<std::string>() == "Hello");
    }
    for (const char *sp : {"Value.ElementExists", "ElementExists", "exists"}) {
      auto s = parser.parse(std::string("s = Scraper().select('body').find('h1', ") + sp + ").set('t')");
      CHECK(s.at("s").scrape_from_string(html)["t"].as<std::string>() == "true");
    }
  }

  SECTION("strict argument validation and scalar-to-list coercion") {
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1', key='a', 'b')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1', key='a', key='b')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1', 'a', key='a')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1').text().set('t', bogus=1)"),
                    std::runtime_error);

    auto coerced = parser.parse("s = Scraper().select('h1').text().filter('Hello').set('t')");
    CHECK(coerced.at("s").scrape_from_string("<h1>Hello</h1>")["t"].as<std::string>() == "Hello");
  }

  SECTION("MAX_DSL_DEPTH allows 200 and rejects 300") {
    std::string ok_nested = std::string(200, '[') + std::string(200, ']');
    CHECK_NOTHROW(parser.parse("let x = " + ok_nested +
                               "\ns = Scraper().select('h1').text().set('t')"));

    std::string deep_nested = std::string(300, '[') + std::string(300, ']');
    CHECK_THROWS_AS(parser.parse("let x = " + deep_nested +
                                 "\ns = Scraper().select('h1').text().set('t')"),
                    std::runtime_error);
  }
}

TEST_CASE("Expanded TDD: DslParser nested conditionals, variable shadowing, and syntax errors",
          "[dsl][tdd][edge]") {
  scraper::dsl::DslParser parser;

  // Nested when_exists / unless_exists / when_match and variable redeclaration
  auto scrapers = parser.parse(R"(
    let target = ".first";
    let target = ".second";
    s = Scraper()
      | $("div.card") {
          when_exists(target) {
            find(target) | tee { -> "val" }
            | when_match("ok") { upper() -> "upper_val" }
          }
          | unless_exists(".missing") {
              text() | squish() -> "fallback"
            }
        };
  )");
  const auto out = scrapers.at("s").scrape_from_string(
      "<div class='card'><span class='first'>no</span><span class='second'>ok</span></div>");
  CHECK(out["val"].as<std::string>() == "ok");
  CHECK(out["upper_val"].as<std::string>() == "OK");
  CHECK(out["fallback"].as<std::string>() == "nook");

  // Unterminated string literal and missing include file throw runtime_error
  CHECK_THROWS_AS(parser.parse("s = Scraper() | $(\"unterminated)"), std::runtime_error);
  CHECK_THROWS_AS(parser.parse("s = Scraper() | include(\"nonexistent_include_12345.dsl\");"),
                  std::runtime_error);
  // Unterminated block comment is treated as comment to EOF
  CHECK_NOTHROW(parser.parse("/* unterminated comment\ns = Scraper();"));
}

TEST_CASE("DslParser security bounds and NUL-dollar preservation",
          "[dsl][security][edge]") {
  scraper::dsl::DslParser parser;

  // Literal NUL + '$' is preserved (not corrupted as escaped \$)
  std::string dsl_with_nul =
      std::string("s = Scraper() | $(\"div\") | text() | prepend(\"a\0$b\") | set(\"k\");", 62);
  auto scrapers = parser.parse(dsl_with_nul);
  const auto res = scrapers.at("s").scrape_from_string("<div>x</div>");
  REQUIRE(res["k"].as_string() == std::string("a\0$bx", 5));

  // Exponential include() amplification is rejected
  std::string amp_include = "s0 = Scraper() | $(\"a\") | text() -> \"x\";\n";
  for (int i = 1; i <= 20; ++i) {
    amp_include += "s" + std::to_string(i) + " = Scraper() | include(s" +
                   std::to_string(i - 1) + ") | include(s" +
                   std::to_string(i - 1) + ");\n";
  }
  CHECK_THROWS_AS(parser.parse(amp_include), std::runtime_error);

  // Exponential let interpolation amplification is rejected
  std::string amp_let = "let s0 = \"" + std::string(1024, 'a') + "\";\n";
  for (int i = 1; i <= 18; ++i) {
    amp_let += "let s" + std::to_string(i) + " = \"${s" +
               std::to_string(i - 1) + "}${s" + std::to_string(i - 1) +
               "}\";\n";
  }
  CHECK_THROWS_AS(parser.parse(amp_let), std::runtime_error);

  // finalize inside pipe or brace block is rejected rather than silently dropped
  CHECK_THROWS_AS(
      parser.parse(R"(pipe p { finalize { set("k", "v") } })"),
      std::runtime_error);

  // Undefined identifier inside list/dict literal must throw instead of becoming a string
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("div") | attr([undefined_ident]) -> "a";)"),
      std::runtime_error);

  // readability(min_text_len=-1) must be rejected
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("body") | readability("r", min_text_len=-1);)"),
      std::runtime_error);
}
