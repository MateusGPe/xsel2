#include "common/json_utils.hpp"
#include "digger/digger.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include "scraper/steps/block_steps.hpp"
#include "scraper/steps/dict_steps.hpp"
#include "scraper/steps/dom_steps.hpp"
#include "scraper/steps/json_steps.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/regex_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <lxml2-query.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "steps_test_helpers.hpp"

TEST_CASE("block_steps extract and parse delimited JS/JSON blocks",
          "[steps][block]") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {
      R"(window.__STATE__ = { user: { name: "Ana", braces: "{ok}" }, count: 3 };
         window.__META__ = [10, 20];)"};

  auto seeker_vals = vals;
  scraper::BlockSeekerStep("window.__STATE__").apply(dummy_node(), seeker_vals, dict);
  REQUIRE(seeker_vals.size() == 1);
  CHECK(seeker_vals[0].front() == '{');
  CHECK(seeker_vals[0].back() == '}');

  scraper::BlockParserStep({"window.__STATE__", "window.__META__"})
      .apply(dummy_node(), vals, dict);
  CHECK(vals.empty());
  REQUIRE(dict.contains("window"));
  REQUIRE(dict["window"].contains("__STATE__"));
  CHECK(dict["window"]["__STATE__"]["user"]["name"].as<std::string>() == "Ana");
  CHECK(dict["window"]["__STATE__"]["count"].as<int64_t>() == 3);
  REQUIRE(dict["window"]["__META__"].is_array());
  CHECK(dict["window"]["__META__"].size() == 2);
}

TEST_CASE("dict_steps cover flatten, filter, remove, rename, merge, sort, dedup",
          "[steps][dict]") {
  jsoncons::json dict = jsoncons::json::parse(R"({
    "meta": {"author": "Bob", "secret": "xyz"},
    "a": [1, 2],
    "b": "3",
    "items": [3, 1, 2, 1]
  })");
  std::vector<std::string> vals;

  scraper::RemoveKeysStep({"secret"}).apply(dummy_node(), vals, dict);
  CHECK_FALSE(dict["meta"].contains("secret"));

  scraper::RenameKeysStep({{"author", "writer"}})
      .apply(dummy_node(), vals, dict);
  CHECK(dict["meta"]["writer"].as<std::string>() == "Bob");

  scraper::MergeKeysStep({"a", "b"}, "combined")
      .apply(dummy_node(), vals, dict);
  CHECK_FALSE(dict.contains("a"));
  CHECK_FALSE(dict.contains("b"));
  REQUIRE(dict["combined"].is_array());
  CHECK(dict["combined"].size() == 3);

  scraper::DeduplicateStep().apply(dummy_node(), vals, dict);
  scraper::SortArrayStep(true).apply(dummy_node(), vals, dict);
  REQUIRE(dict["items"] == jsoncons::json::parse("[1, 2, 3]"));

  scraper::FilterDictStep({"writer", "items"}).apply(dummy_node(), vals, dict);
  CHECK(dict.contains("meta"));
  CHECK(dict.contains("items"));
  CHECK_FALSE(dict.contains("combined"));

  scraper::FlattenDictStep().apply(dummy_node(), vals, dict);
  CHECK(dict["meta_writer"].as<std::string>() == "Bob");
}


TEST_CASE("json_steps cover json_parse, json_dump, csv, and schema",
          "[steps][json]") {
  const std::string html = R"(
    <html><body>
      <script id="data">{"a": 1, /* comment */ "b": [10, 20,],}</script>
      <pre id="csv">name,qty
Widget,3
</pre>
    </body></html>
  )";

  scraper::ScraperBuilder sb;
  sb.Select("#data")
      .Text()
      .JsonParse("payload", {/*allow_comments=*/true,
                             /*allow_trailing_comma=*/true})
      .Select("#csv")
      .Text()
      .Trim()
      .CsvParse("rows")
      .JsonSchema(jsoncons::json::parse(R"({
        "type": "object",
        "required": ["payload", "rows"]
      })"));

  const auto out = sb.scrape_from_string(html);
  CHECK(out["payload"]["a"].as<int>() == 1);
  CHECK(out["payload"]["b"][1].as<int>() == 20);
  REQUIRE(out["rows"].is_array());
  CHECK(out["rows"][0]["name"].as<std::string>() == "Widget");
  CHECK(out["rows"][0]["qty"].as<int>() == 3);

  // Non-strict json_schema records errors into error_key
  scraper::ScraperBuilder sb_nonstrict;
  sb_nonstrict.Select("#data")
      .Text()
      .JsonParse("payload", {/*allow_comments=*/true,
                             /*allow_trailing_comma=*/true})
      .JsonSchema(
          jsoncons::json::parse(
              R"({"type": "object", "required": ["missing_field"]})"),
          /*strict=*/false, "_errors");
  const auto out_err = sb_nonstrict.scrape_from_string(html);
  REQUIRE(out_err.contains("_errors"));
  CHECK(out_err["_errors"].is_array());
  CHECK_FALSE(out_err["_errors"].empty());

  // JsonDump
  jsoncons::json dict = jsoncons::json::parse(R"({"decoded": {"x": 7}})");
  std::vector<std::string> vals;
  scraper::JsonDumpStep(false, 2, "decoded")
      .apply(dummy_node(), vals, dict);
  REQUIRE(vals.size() == 1);
  CHECK(vals[0] == R"({"x":7})");

  // Lenient JS/JSON mode on JsonParseStep
  scraper::ScraperBuilder sb_lenient;
  sb_lenient.Select("#js")
      .Text()
      .JsonParse("js_data", {}, /*strict=*/true, {}, /*lenient=*/true);
  const auto out_lenient = sb_lenient.scrape_from_string(
      R"(<script id="js">{unquoted: 'hello' + ' world', flag: true, missing: undefined, trailing: [1, 2,],}</script>)");
  REQUIRE(out_lenient.contains("js_data"));
  CHECK(out_lenient["js_data"]["unquoted"].as<std::string>() == "hello world");
  CHECK(out_lenient["js_data"]["flag"].as<bool>() == true);
  CHECK(out_lenient["js_data"]["missing"].is_null());
  CHECK(out_lenient["js_data"]["trailing"].size() == 2);

  // Lenient mode on empty or whitespace/punctuation-only input does not throw
  // even with strict=true, and skips inserting an empty/null result when allow_empty=false.
  const auto out_lenient_empty = sb_lenient.scrape_from_string(
      R"(<script id="js">{}</script>)");
  CHECK(!out_lenient_empty.contains("js_data"));

  const auto out_lenient_blank = sb_lenient.scrape_from_string(
      R"(<script id="js">   </script>)");
  CHECK(!out_lenient_blank.contains("js_data"));
}

TEST_CASE("Edge cases: RegexExtractStep INT_MIN, SubstringStep, and FlattenDictStep depth",
          "[steps][edge]") {
  // INT_MIN group_index must not trigger signed overflow UB
  std::vector<std::string> vals = {"a=1"};
  jsoncons::json dict = jsoncons::json::object();
  scraper::RegexExtractStep("(\\w+)=(\\d+)", std::numeric_limits<int>::min())
      .apply(dummy_node(), vals, dict);
  CHECK(vals.empty());

  // SubstringStep negative start and negative length
  std::vector<std::string> sub_vals = {"abcdef"};
  scraper::SubstringStep(-4, -1).apply(dummy_node(), sub_vals, dict);
  REQUIRE(sub_vals.size() == 1);
  CHECK(sub_vals[0] == "cde");

  // FlattenDictStep enforces MAX_JSON_DEPTH on deeply nested arrays
  jsoncons::json deep = 1;
  for (int i = 0; i <= xsel::common::MAX_JSON_DEPTH + 2; ++i) {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(deep));
    deep = std::move(arr);
  }
  std::vector<std::string> empty_vals;
  CHECK_THROWS_AS(
      scraper::FlattenDictStep().apply(dummy_node(), empty_vals, deep),
      std::runtime_error);

  // BlockSeekerStep ignores braces and quotes inside JS comments
  std::vector<std::string> commented = {
      "window.__DATA__ = {\n"
      "  // comment with unmatched { and \"\n"
      "  /* block comment with } and ' */\n"
      "  ok: 42\n"
      "};"};
  scraper::BlockSeekerStep("window.__DATA__").apply(dummy_node(), commented, dict);
  REQUIRE(commented.size() == 1);
  const auto parsed_block = digger::parse_object(commented[0], true);
  CHECK(parsed_block["ok"].as<int64_t>() == 42);
}

TEST_CASE("type steps: parse_number normalises valid text and drops unparseable values",
          "[steps][type][edge]") {
  const auto r1 = run_pipeline("parse_number()", "1,234.50");
  REQUIRE(r1.contains("out"));
  CHECK(r1["out"].as<std::string>() == "1234.50");
  CHECK(run_pipeline("parse_number()", "-7")["out"].as<std::string>() == "-7");

  for (const char *bad : {"", "abc", "--", "NaN", "1e999999"}) {
    INFO("input='" << bad << "'");
    CHECK(run_pipeline("parse_number()", bad) == jsoncons::json::object());
  }
}

TEST_CASE("type steps: parse_date emits ISO-8601 and drops impossible dates",
          "[steps][type][date][edge]") {
  const auto iso = [](const std::string &v) {
    return run_pipeline("parse_date(\"%Y-%m-%d\", output=\"iso\")", v);
  };
  CHECK(iso("2024-02-29")["out"].as<std::string>() == "2024-02-29T00:00:00Z");
  // Non-leap-year Feb 29, month 13, month 0, garbage and empty input yield no
  // value (and in particular are not rolled over to a neighbouring date).
  for (const char *bad : {"2023-02-29", "2024-13-01", "2024-00-10", "not a date", ""}) {
    INFO("date='" << bad << "'");
    CHECK(iso(bad) == jsoncons::json::object());
  }
}

TEST_CASE("json steps: malformed JSON fails under ThrowOnError",
          "[steps][json][edge]") {
  scraper::dsl::DslParser parser;
  auto s = parser.parse(R"(s = Scraper() | $("p") { text | json_parse() -> "j" };)");
  auto &sc = s.at("s");
  sc.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  CHECK_THROWS_AS((void)sc.scrape_from_string("<p>{bad</p>"), std::exception);
  CHECK_THROWS_AS((void)sc.scrape_from_string("<p>[1,2,</p>"), std::exception);
  // A parsed object result is merged into the top-level dict.
  const auto good = sc.scrape_from_string(R"(<p>{"a":[1,2]}</p>)");
  REQUIRE(good.contains("a"));
  REQUIRE(good["a"].is_array());
  CHECK(good["a"][1].as<int>() == 2);
}

TEST_CASE("block steps: unclosed, nested, and string-embedded delimiters",
          "[steps][block][edge]") {
  scraper::dsl::DslParser parser;
  auto s = parser.parse(R"(s = Scraper() | $("script") { text | js_block("cfg") -> "c" };)");
  auto &sc = s.at("s");
  const auto nested = sc.scrape_from_string(
      R"(<script>var cfg = {a: {b: "}"}, c: [1, {d: 2}]};</script>)");
  // js_block returns the raw balanced block text; the "}" inside the string
  // literal must not terminate it early.
  REQUIRE(nested.contains("c"));
  CHECK(nested["c"].as<std::string>() == R"({a: {b: "}"}, c: [1, {d: 2}]})");

  CHECK_NOTHROW((void)sc.scrape_from_string("<script>var cfg = {a: {b: </script>"));
  CHECK_NOTHROW((void)sc.scrape_from_string("<script></script>"));
  CHECK_NOTHROW((void)sc.scrape_from_string("<script>var cfg = </script>"));
}

TEST_CASE("block steps: adversarial regex, template interpolation, comment decoys, caps, and strict mode",
          "[steps][block][adversarial]") {
  SECTION("regex literals with braces vs division operator") {
    const std::string js =
        R"(var x = a / b / c; window.__STATE__ = {re: /[}\/{}]/g, ok: true};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({re: /[}\/{}]/g, ok: true})");
    CHECK(res.bytes_scanned > 0);
  }

  SECTION("division after identifier/paren does not swallow closing brace as regex") {
    const std::string js =
        R"(window.__STATE__ = {ratio: (a + b) / 2, next: c / 3, ok: true};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({ratio: (a + b) / 2, next: c / 3, ok: true})");
  }

  SECTION("template literal with nested ${...} object and escaped backtick") {
    const std::string js =
        R"(window.__STATE__ = {t: `hi ${fn({nested: 1})} \`end\``, ok: true};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({t: `hi ${fn({nested: 1})} \`end\``, ok: true})");
  }

  SECTION("prefix inside comment or string literal is ignored before real assignment") {
    const std::string js =
        R"(/* window.__STATE__ = {stale: 1} */ const s = "window.__STATE__ = {fake: 2}"; window.__STATE__ = {real: 3};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({real: 3})");
  }

  SECTION("BlockStatus distinguishes PrefixNotFound, NoOpeningDelimiter, UnbalancedBlock, ScanLimitExceeded") {
    auto r1 = scraper::detail::block_seeker_extract_with_status(
        "var other = {a:1};", "window.__STATE__ =");
    CHECK(r1.status == scraper::BlockStatus::PrefixNotFound);
    CHECK(r1.block.empty());

    auto r2 = scraper::detail::block_seeker_extract_with_status(
        "window.__STATE__ = 42;", "window.__STATE__ =");
    CHECK(r2.status == scraper::BlockStatus::NoOpeningDelimiter);
    CHECK(r2.block.empty());

    auto r3 = scraper::detail::block_seeker_extract_with_status(
        "window.__STATE__ = {a: {b: 1};", "window.__STATE__ =");
    CHECK(r3.status == scraper::BlockStatus::UnbalancedBlock);
    CHECK(r3.block.empty());

    auto r4 = scraper::detail::block_seeker_extract_with_status(
        "window.__STATE__ = {a: 1, b: 2, c: 3};", "window.__STATE__ =", 12);
    CHECK(r4.status == scraper::BlockStatus::ScanLimitExceeded);
    CHECK(r4.block.empty());
  }

  SECTION("strict=true throws on prefix miss, unbalanced block, empty/partial parse_js, and scan limit") {
    scraper::ExecutionContext ctx;
    scraper::ExtractionMetrics metrics;
    ctx.metrics = &metrics;

    std::vector<std::string> miss_vals = {"var x = 1;"};
    jsoncons::json dict = jsoncons::json::object();
    CHECK_THROWS_AS(
        scraper::BlockSeekerStep("window.__STATE__ =", true)
            .apply(dummy_node(), miss_vals, dict, ctx),
        std::runtime_error);
    CHECK(metrics.js_block_attempts == 1);
    CHECK(metrics.js_block_prefix_misses == 1);

    std::vector<std::string> unbal_vals = {"window.__STATE__ = {a: 1"};
    CHECK_THROWS_AS(
        scraper::BlockSeekerStep("window.__STATE__ =", true)
            .apply(dummy_node(), unbal_vals, dict, ctx),
        std::runtime_error);
    CHECK(metrics.js_block_unbalanced == 1);

    std::vector<std::string> partial_vals = {"{a: {b: 1"};
    CHECK_THROWS_AS(
        scraper::ParseStep("state", true, scraper::InsertOptions{}, true)
            .apply(dummy_node(), partial_vals, dict, ctx),
        std::runtime_error);
    CHECK(metrics.parse_js_partial == 1);
  }
}

TEST_CASE("dict steps tolerate missing keys and non-object inputs", "[steps][dict][edge]") {
  scraper::ScraperBuilder sb;
  sb.Select("p").Text().Set("v").RenameKeys({{"missing", "other"}}).OmitKeys({"nope"});
  const auto out = sb.scrape_from_string("<p>x</p>");
  CHECK(out["v"].as<std::string>() == "x");
  CHECK(out.size() == 1);
  CHECK_NOTHROW((void)sb.scrape_from_string(""));
}

TEST_CASE("Slicing, typed casting, JS/JSON, and MAX_JSON_DEPTH edge cases",
          "[steps][types][json][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("nth/slice invalid bounds and default whitespace dropping") {
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('li').nth(-2).set('t')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('li').slice(3, 1).set('t')"),
                    std::runtime_error);

    const auto def = parser.parse("s = Scraper().select('h1').text().default('N/A').set('t')")
                         .at("s").scrape_from_string("<h1>   </h1>");
    CHECK(def["t"].as<std::string>() == "N/A");
  }

  SECTION("typed casting: K/M/B/T, accounting negative, bool, and unparseable") {
    const auto num1 = parser.parse("s = Scraper().select('span').text().parse_number(compact=true).set('v', type='float')")
                          .at("s").scrape_from_string("<span>1.5K</span>");
    CHECK(num1["v"].as<double>() == Catch::Approx(1500.0));

    const auto num2 = parser.parse("s = Scraper().select('span').text().parse_number().set('v', type='float')")
                          .at("s").scrape_from_string("<span>($12.50)</span>");
    CHECK(num2["v"].as<double>() == Catch::Approx(-12.50));

    const auto b1 = parser.parse("s = Scraper().select('span').text().set('ok', type='bool')")
                        .at("s").scrape_from_string("<span>in stock</span>");
    CHECK(b1["ok"].as<bool>() == true);
  }

  SECTION("json_parse strict=false swallows bad JSON and MAX_JSON_DEPTH 1024 rejects 1100") {
    const auto lenient = parser.parse("s = Scraper().select('script').text().json_parse('d', strict=false)")
                             .at("s").scrape_from_string("<script>{bad json</script>");
    CHECK_FALSE(lenient.contains("d"));

    std::string deep;
    for (int i = 0; i < 1100; ++i) deep += "{\"a\":";
    deep += "1";
    for (int i = 0; i < 1100; ++i) deep += "}";
    auto s = parser.parse("s = Scraper().select('script').text().json_parse('d')");
    s.at("s").set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    CHECK_THROWS_AS(s.at("s").scrape_from_string("<script>" + deep + "</script>"),
                    std::exception);
  }
}

TEST_CASE("Wave 2 new steps: JSON/Dict and Types/Dates/Price", "[steps][wave2]") {
  scraper::dsl::DslParser parser;

  SECTION("unflatten_keys, json_pointer, json_merge_patch, json_patch, group_by") {
    jsoncons::json doc = jsoncons::json::parse(
        R"({"user.name":"Alice","user.age":30,"items":[{"cat":"a","id":1},{"cat":"b","id":2},{"cat":"a","id":3}]})");
    std::vector<std::string> v;
    scraper::UnflattenDictStep(".").apply(dummy_node(), v, doc);
    CHECK(doc["user"]["name"].as<std::string>() == "Alice");
    CHECK(doc["user"]["age"].as<int>() == 30);

    scraper::JsonPointerStep("/user/name", "extracted_name")
        .apply(dummy_node(), v, doc);
    CHECK(doc["extracted_name"].as<std::string>() == "Alice");

    scraper::JsonMergePatchStep(R"({"user":{"age":31},"extra":true})")
        .apply(dummy_node(), v, doc);
    CHECK(doc["user"]["age"].as<int>() == 31);
    CHECK(doc["extra"].as<bool>() == true);

    scraper::JsonPatchStep(
        R"([{"op":"replace","path":"/extracted_name","value":"Bob"}])")
        .apply(dummy_node(), v, doc);
    CHECK(doc["extracted_name"].as<std::string>() == "Bob");

    scraper::GroupByStep("items", "cat", "grouped").apply(dummy_node(), v, doc);
    CHECK(doc["grouped"]["a"].size() == 2);
    CHECK(doc["grouped"]["b"].size() == 1);
  }

  SECTION("format_date, parse_price, parse_bytes via DSL") {
    const auto out =
        parser
            .parse(R"(
s = Scraper()
  .select('.dt').text().format_date('%Y/%m/%d', tz='UTC', key='date_fmt')
  .select('.p1').text().parse_price(key='p_usd')
  .select('.p2').text().parse_price(prefix='eur_')
  .select('.p3').text().parse_price(key='p_brl')
  .select('.sz').text().parse_bytes(unit='mib', key='size_mib')
)")
            .at("s")
            .scrape_from_string(
                "<div class='dt'>2025-03-15T14:30:00Z</div>"
                "<div class='p1'>$1,299.99</div>"
                "<div class='p2'>€49,90</div>"
                "<div class='p3'>R$ 2.500,50</div>"
                "<div class='sz'>512 MiB</div>");

    CHECK((out.at("date_fmt").as<std::string>() == "2025/03/15"));
    CHECK((out.at("p_usd").at("amount").as<double>() == Catch::Approx(1299.99)));
    CHECK((out.at("p_usd").at("currency").as<std::string>() == "USD"));
    CHECK((out.at("eur_amount").as<double>() == Catch::Approx(49.90)));
    CHECK((out.at("eur_currency").as<std::string>() == "EUR"));
    CHECK((out.at("p_brl").at("amount").as<double>() == Catch::Approx(2500.50)));
    CHECK((out.at("p_brl").at("currency").as<std::string>() == "BRL"));
    CHECK((out.at("size_mib").as<double>() == Catch::Approx(512.0)));
  }

  SECTION("parse_number SI metric prefixes (si=true) vs compact=true") {
    const auto out =
        parser
            .parse(R"(
s = Scraper()
  .select('.k').text().parse_number(key='k', si=true)
  .select('.M').text().parse_number(key='M', si=true)
  .select('.da').text().parse_number(key='da', si=true)
  .select('.m').text().parse_number(key='m', si=true)
  .select('.mu').text().parse_number(key='mu', si=true)
  .select('.n').text().parse_number(key='n', si=true)
  .select('.compact_m').text().parse_number(key='compact_m', compact=true)
  .select('.px').text().parse_number(key='px', si=true)
)")
            .at("s")
            .scrape_from_string(
                "<span class='k'>1.5k</span>"
                "<span class='M'>2.3M</span>"
                "<span class='da'>4da</span>"
                "<span class='m'>450m</span>"
                "<span class='mu'>10µ</span>"
                "<span class='n'>5n</span>"
                "<span class='compact_m'>2.5m</span>"
                "<span class='px'>100px</span>");

    CHECK((out.at("k").as<double>() == Catch::Approx(1500.0)));
    CHECK((out.at("M").as<double>() == Catch::Approx(2300000.0)));
    CHECK((out.at("da").as<double>() == Catch::Approx(40.0)));
    CHECK((out.at("m").as<double>() == Catch::Approx(0.45)));
    CHECK((out.at("mu").as<double>() == Catch::Approx(1e-5)));
    CHECK((out.at("n").as<double>() == Catch::Approx(5e-9)));
    CHECK((out.at("compact_m").as<double>() == Catch::Approx(2500000.0)));
    CHECK((out.at("px").as<double>() == Catch::Approx(100.0)));
  }

  SECTION("parse_number loose/internet SI prefixes (si_loose=true)") {
    const auto out =
        parser
            .parse(R"(
s = Scraper()
  .select('.K').text().parse_number(key='K', si_loose=true)
  .select('.m').text().parse_number(key='m', si_loose=true)
  .select('.M').text().parse_number(key='M', si_loose=true)
  .select('.g').text().parse_number(key='g', si_loose=true)
  .select('.b').text().parse_number(key='b', si_loose=true)
  .select('.t').text().parse_number(key='t', si_loose=true)
  .select('.mu').text().parse_number(key='mu', si_loose=true)
  .select('.n').text().parse_number(key='n', si_loose=true)
  .select('.da').text().parse_number(key='da', si_loose=true)
  .select('.mb').text().parse_number(key='mb', si_loose=true)
  .select('.override').text().parse_number(key='override', si=true, si_loose=true)
)")
            .at("s")
            .scrape_from_string(
                "<span class='K'>1.5K</span>"
                "<span class='m'>2.5m</span>"
                "<span class='M'>2.5M</span>"
                "<span class='g'>3g</span>"
                "<span class='b'>4.2b</span>"
                "<span class='t'>1.1t</span>"
                "<span class='mu'>10µ</span>"
                "<span class='n'>5n</span>"
                "<span class='da'>4da</span>"
                "<span class='mb'>100MB</span>"
                "<span class='override'>2m</span>");

    CHECK((out.at("K").as<double>() == Catch::Approx(1500.0)));
    CHECK((out.at("m").as<double>() == Catch::Approx(2500000.0)));
    CHECK((out.at("M").as<double>() == Catch::Approx(2500000.0)));
    CHECK((out.at("g").as<double>() == Catch::Approx(3e9)));
    CHECK((out.at("b").as<double>() == Catch::Approx(4.2e9)));
    CHECK((out.at("t").as<double>() == Catch::Approx(1.1e12)));
    CHECK((out.at("mu").as<double>() == Catch::Approx(1e-5)));
    CHECK((out.at("n").as<double>() == Catch::Approx(5e-9)));
    CHECK((out.at("da").as<double>() == Catch::Approx(40.0)));
    CHECK((out.at("mb").as<double>() == Catch::Approx(100.0)));
    CHECK((out.at("override").as<double>() == Catch::Approx(2000000.0)));
  }

  SECTION("Hardening: UnflattenDictStep depth and empty segments, JsonPointer, FormatDate, ParseBytes, ParsePrice") {
    // 1. UnflattenDictStep: empty segments stay literal, excessive depth throws
    jsoncons::json empty_seg = jsoncons::json::object();
    empty_seg.insert_or_assign(".a", 1);
    empty_seg.insert_or_assign("a..b", 2);
    empty_seg.insert_or_assign("a.", 3);
    empty_seg.insert_or_assign("ok.key", 4);
    std::vector<std::string> empty_vals;
    scraper::UnflattenDictStep(".").apply(dummy_node(), empty_vals, empty_seg);
    CHECK(empty_seg.at(".a").as<int>() == 1);
    CHECK(empty_seg.at("a..b").as<int>() == 2);
    CHECK(empty_seg.at("a.").as<int>() == 3);
    CHECK(empty_seg.at("ok").at("key").as<int>() == 4);

    std::string deep_key = "k";
    for (int i = 0; i < xsel::common::MAX_JSON_DEPTH + 10; ++i) {
      deep_key += ".k";
    }
    jsoncons::json deep_in = jsoncons::json::object();
    deep_in.insert_or_assign(deep_key, 1);
    CHECK_THROWS_AS(
        scraper::UnflattenDictStep(".").apply(dummy_node(), empty_vals, deep_in),
        std::runtime_error);

    // 2. JsonPointerStep: invalid RFC 6901 syntax throws at construction
    CHECK_THROWS_AS(scraper::JsonPointerStep("no_leading_slash"),
                    std::invalid_argument);
    CHECK_THROWS_AS(scraper::JsonPointerStep("/bad~2escape"),
                    std::invalid_argument);
    CHECK_NOTHROW(scraper::JsonPointerStep(""));
    CHECK_NOTHROW(scraper::JsonPointerStep("/a~0b/c~1d"));

    // 3. FormatDateStep: invalid timezone throws at construction
    CHECK_THROWS_AS(
        scraper::FormatDateStep("%Y-%m-%d", "Invalid/Zone_Name"),
        std::invalid_argument);

    // 4. ParseBytesStep: invalid unit throws at construction, commas & overflow
    CHECK_THROWS_AS(scraper::ParseBytesStep("invalid_unit"),
                    std::invalid_argument);
    {
      jsoncons::json dict = jsoncons::json::object();
      std::vector<std::string> vals = {"1,024 KB", "1,5 MB", "1,500,000 B"};
      scraper::ParseBytesStep("bytes", "b").apply(dummy_node(), vals, dict);
      REQUIRE(dict.at("b").size() == 3);
      CHECK(dict.at("b")[0].as<int64_t>() == 1024000);
      CHECK(dict.at("b")[1].as<int64_t>() == 1500000);
      CHECK(dict.at("b")[2].as<int64_t>() == 1500000);
    }
    {
      jsoncons::json dict = jsoncons::json::object();
      std::vector<std::string> huge = {"99999999999999999999 PB"};
      CHECK_NOTHROW(
          scraper::ParseBytesStep("bytes", "b").apply(dummy_node(), huge, dict));
      CHECK(dict.at("b").is_double());
    }

    // 5. ParsePriceStep: prefix with multiple values writes arrays
    {
      jsoncons::json dict = jsoncons::json::object();
      std::vector<std::string> prices = {"$10.50", "€20,00"};
      scraper::ParsePriceStep("", "price_").apply(dummy_node(), prices, dict);
      REQUIRE(dict.at("price_amount").is_array());
      REQUIRE(dict.at("price_currency").is_array());
      CHECK((dict.at("price_amount")[0].as<double>() == Catch::Approx(10.5)));
      CHECK((dict.at("price_amount")[1].as<double>() == Catch::Approx(20.0)));
      CHECK(dict.at("price_currency")[0].as<std::string>() == "USD");
      CHECK(dict.at("price_currency")[1].as<std::string>() == "EUR");
    }
  }
}
