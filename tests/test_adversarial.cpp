#include <catch2/catch_test_macros.hpp>

#include "digger/digger.hpp"
#include "query/json_query.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"

#ifdef XSEL_USE_WARC
#include "warc/byte_source.hpp"
#include "warc/http_payload.hpp"
#include "warc/warc_reader.hpp"
#endif

#include <string>

TEST_CASE("Adversarial deeply nested and malformed HTML is deterministic",
          "[adversarial][scraper]") {
  std::string deep;
  for (int i = 0; i < 120; ++i) {
    deep += "<div>";
  }
  deep += "<span class=\"leaf\">ok</span>";
  for (int i = 0; i < 120; ++i) {
    deep += "</div>";
  }

  scraper::dsl::DslParser parser;
  auto builders = parser.parse(R"(
    Main := Scraper()
      .find("span.leaf", Value.Text)
      .set("leaf");
  )");
  REQUIRE(builders.contains("Main"));
  auto sc = builders["Main"];
  sc.set_error_policy(scraper::ErrorPolicy::LogAndContinue);

  auto out1 = sc.scrape_from_string(deep);
  auto out2 = sc.scrape_from_string(deep);
  std::string s1;
  std::string s2;
  out1.dump(s1);
  out2.dump(s2);
  REQUIRE(s1 == s2);

  // Embedded null bytes, invalid UTF-8, unclosed comments/tags.
  std::string junk("<div>unclosed<!--");
  junk.push_back('\0');
  junk.append("\xff\xfe\xc0\xaf<span>tail");
  auto junk_out = sc.scrape_from_string(junk);
  (void)junk_out;

  // Regression: ThrowOnError on empty/unparseable content must throw, not call std::terminate().
  sc.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  REQUIRE_THROWS_AS(sc.scrape_from_string(""), std::runtime_error);
}

TEST_CASE("Adversarial malformed DSL scripts fail cleanly without crashing",
          "[adversarial][dsl]") {
  const char *bad_inputs[] = {
      "",
      "scraper {",
      "scraper A { x = css(\"div",
      "scraper A { x = css(\"a\").unknown_step_xyz(); }",
      "let a = \"${a}\"; scraper A { x = css(\"${a}\"); }",
      "pipe p = trim() | | lower();",
      "scraper A { x = block(\"b\") { y = block(\"c\") { ",
  };

  for (const char *src : bad_inputs) {
    scraper::dsl::DslParser parser;
    try {
      auto res = parser.parse(src);
      (void)res;
    } catch (const std::exception &) {
      SUCCEED();
    }
  }
}

TEST_CASE("Adversarial JSON, JMESPath, JSONPath, and CSV inputs",
          "[adversarial][query]") {
  std::string deep = std::string(128, '[') + "1" + std::string(128, ']');
  xsel::query::JsonParseOptions opts;
  opts.max_nesting_depth = 32;
  REQUIRE_THROWS(xsel::query::parse_json(deep, opts));

  auto doc = xsel::query::parse_json(R"({"a":[1,2,3],"b":{"c":"hi"}})");
  REQUIRE_THROWS(xsel::query::evaluate_jmespath(doc, "[[[invalid"));
  REQUIRE_THROWS(xsel::query::evaluate_jsonpath(doc, "$[?(@.x ==="));

  // Malformed CSV quotes should not crash.
  try {
    auto csv = xsel::query::decode_csv("a,b\n\"unclosed,2\n3,4\n");
    (void)xsel::query::encode_csv(csv);
  } catch (const std::exception &) {
    SUCCEED();
  }
}

TEST_CASE("Adversarial digger inputs respect max_tokens and are deterministic",
          "[adversarial][digger]") {
  std::string huge = "[";
  for (int i = 0; i < 500; ++i) {
    huge += "1,";
  }
  huge += "1]";

  digger::ParseOptions opts;
  opts.simplify = true;
  opts.max_tokens = 100;

  jsoncons::json out1;
  digger::ParseDiagnostics diag1;
  digger::parse_object_into(huge, out1, opts, &diag1);
  REQUIRE(diag1.token_limit_exceeded);

  jsoncons::json out2;
  digger::ParseDiagnostics diag2;
  digger::parse_object_into(huge, out2, opts, &diag2);
  std::string s1;
  std::string s2;
  out1.dump(s1);
  out2.dump(s2);
  REQUIRE(s1 == s2);

  // Unbalanced delimiters + nested JSON.parse.
  jsoncons::json unbalanced;
  digger::parse_object_into(
      R"({a: JSON.parse("{\"x\": [1, 2"), b: (((1 + 2)", unbalanced, true);
  (void)unbalanced;
}

#ifdef XSEL_USE_WARC
TEST_CASE("Adversarial malformed WARC and HTTP payloads",
          "[adversarial][warc]") {
  REQUIRE_THROWS(xsel::warc::parse_http_response(
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZZZZ\r\nbody",
      1024));

  xsel::warc::WarcLimits limits;
  limits.max_record_bytes = 64 * 1024;
  limits.max_header_bytes = 8 * 1024;
  auto src = std::make_unique<xsel::warc::MemoryByteSource>(
      "WARC/1.0\r\nContent-Length: 999999999999\r\n\r\ntruncated");
  xsel::warc::WarcReader reader(std::move(src), limits);
  xsel::warc::WarcRecord rec;
  std::string err;
  REQUIRE_FALSE(reader.next(rec, err));
}
#endif
