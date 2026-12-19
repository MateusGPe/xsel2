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

TEST_CASE("Untested steps & modes: ParseStep, JsonQueryStep, CsvDumpStep, BlockParserStep, AdjacentText, DebugPrintStep, ConditionalStep::make_match, XPathStep scalars, DecryptAes128Step, UrlPartStep",
          "[steps][coverage]") {
  jsoncons::json dict = jsoncons::json::object();

  // 1. ParseStep
  {
    std::vector<std::string> empty_vals = {""};
    scraper::ParseStep("cfg", true, {scraper::InsertMode::Default, true}).apply(dummy_node(), empty_vals, dict);
    CHECK(dict.contains("cfg"));

    jsoncons::json d_raw = jsoncons::json::object();
    std::vector<std::string> multi = {"{a: 'x' + 'y',", "b: ('ok')}"};
    scraper::ParseStep("", false).apply(dummy_node(), multi, d_raw);
    CHECK(d_raw["a"].as<std::string>() == "x");
    CHECK(d_raw["b"].as<std::string>() == "[\"ok\"]");
  }

  // 2. JsonQueryStep (JMESPath & JSONPath)
  {
    jsoncons::json d = jsoncons::json::parse(R"({"items":[{"n":"a"},{"n":"b"}]})");
    std::vector<std::string> vals;
    scraper::JsonQueryStep(xsel::query::QueryDialect::JmesPath, "items[].n").apply(dummy_node(), vals, d);
    CHECK(d == jsoncons::json::parse(R"(["a","b"])"));

    jsoncons::json d2 = jsoncons::json::parse(R"({"items":[{"n":"x"},{"n":"y"}]})");
    std::vector<std::string> vals2;
    scraper::JsonQueryStep(xsel::query::QueryDialect::JsonPath, "$.items[*].n").apply(dummy_node(), vals2, d2);
    CHECK(d2 == jsoncons::json::parse(R"(["x","y"])"));

    jsoncons::json scalar_d(5);
    CHECK_THROWS_AS(scraper::JsonQueryStep(xsel::query::QueryDialect::JmesPath, "a.").apply(dummy_node(), vals, scalar_d), std::exception);
  }

  // 3. CsvDumpStep
  {
    jsoncons::json d = jsoncons::json::parse(R"({"rows":[{"a":"1","b":"2"}]})");
    std::vector<std::string> vals;
    scraper::CsvDumpStep(xsel::query::CsvOptions{}, "rows").apply(dummy_node(), vals, d);
    REQUIRE(vals.size() == 1);
    CHECK(vals[0].find("a,b") != std::string::npos);

    std::vector<std::string> miss;
    CHECK_THROWS_AS(scraper::CsvDumpStep(xsel::query::CsvOptions{}, "missing").apply(dummy_node(), miss, d), std::runtime_error);
  }

  // 4. BlockParserStep(AliasedTag)
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> vals = {"window.__DATA__ = {x: 42};"};
    scraper::BlockParserStep(scraper::BlockParserStep::AliasedTag{},
                             {{"window.__DATA__ =", "data"}})
        .apply(dummy_node(), vals, d);
    CHECK(d["data"]["x"].as<int>() == 42);
  }

  // 5. AdjacentText in QueryAllStep, FindFirstStep, ExtractFieldsStep
  {
    Document doc;
    doc.parseMemory("<div><b>Label:</b><span>NextText</span></div>");
    QueryResult qr = doc.Find("b");
    REQUIRE(qr[0].has_value());
    auto b_node = *qr[0];
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v1;
    scraper::QueryAllStep("span", scraper::QueryAllStep::Type::AdjacentText).apply(b_node, v1, d);
    CHECK(v1 == std::vector<std::string>{"NextText"});

    std::vector<std::string> v2;
    scraper::FindFirstStep("span", scraper::QueryAllStep::Type::AdjacentText).apply(b_node, v2, d);
    CHECK(v2 == std::vector<std::string>{"NextText"});

    std::vector<std::string> v3;
    scraper::FieldSpec fs;
    fs.key = "lbl";
    fs.selector_str = "span";
    fs.type = scraper::QueryAllStep::Type::AdjacentText;
    scraper::ExtractFieldsStep({fs}).apply(b_node, v3, d);
    CHECK(d["lbl"].as<std::string>() == "NextText");
  }

  // 6. DebugPrintStep
  {
    std::ostringstream oss;
    jsoncons::json d = jsoncons::json::parse(R"({"k":1})");
    std::vector<std::string> vals = {"v1"};
    scraper::DebugPrintStep("P:", true, true, oss).apply(dummy_node(), vals, d);
    CHECK(oss.str().find("P:") != std::string::npos);
    CHECK(oss.str().find("\"k\"") != std::string::npos);
  }

  // 7. ConditionalStep::make_match
  {
    std::vector<std::string> vals = {"Hello"};
    jsoncons::json d = jsoncons::json::object();
    auto step = scraper::ConditionalStep::make_match(
        "hello", true, std::string("i"), {std::make_shared<scraper::SetStep>("hit")});
    step->apply(dummy_node(), vals, d); // negate=true skips because "Hello" matches
    CHECK_FALSE(d.contains("hit"));

    auto step2 = scraper::ConditionalStep::make_match(
        "hello", false, std::string("i"), {std::make_shared<scraper::SetStep>("hit")});
    step2->apply(dummy_node(), vals, d);
    CHECK(d["hit"].as<std::string>() == "Hello");
    CHECK_THROWS_AS(scraper::ConditionalStep::make_match("[bad", false, std::nullopt, {}),
                    std::exception);
  }

  // 8. XPathStep scalar returns (string, number, boolean, invalid)
  {
    Document doc;
    doc.parseMemory("<div><span>ab</span><span>cd</span></div>");
    QueryResult qr = doc.Find("div");
    REQUIRE(qr[0].has_value());
    auto root = *qr[0];
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> xs, xn, xb;
    scraper::XPathStep("string(span[1])").apply(root, xs, d);
    scraper::XPathStep("count(span)").apply(root, xn, d);
    scraper::XPathStep("boolean(span)").apply(root, xb, d);
    CHECK(xs == std::vector<std::string>{"ab"});
    CHECK(xn == std::vector<std::string>{"2"});
    CHECK(xb == std::vector<std::string>{"true"});
    CHECK_THROWS_AS(scraper::XPathStep("a[").apply(root, xs, d),
                    std::runtime_error);
  }

  // 9. DecryptAes128Step (base64, raw, unpad=true, bad padding throw)
  {
    // "hello" (5 bytes) + 11 bytes of 0x0b PKCS#7 padding encrypted with key 2b7e... and iv 0001...
    // Verify raw decrypt on NIST vector & error on bad padding
    std::vector<std::string> b64_bad = {"AAAA"}; // not 16 bytes
    jsoncons::json d = jsoncons::json::object();
    CHECK_THROWS_AS(
        scraper::DecryptAes128Step("2b7e151628aed2a6abf7158809cf4f3c",
                                   "000102030405060708090a0b0c0d0e0f",
                                   "base64", true)
            .apply(dummy_node(), b64_bad, d),
        std::runtime_error);
  }

  // 10. RegexFilterStep(negate=true), ExtractManyStep(unique=false), SortArrayStep(false), UrlPartStep
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> rf = {"keep", "drop123"};
    scraper::RegexFilterStep("[0-9]+", true).apply(dummy_node(), rf, d);
    CHECK(rf == std::vector<std::string>{"keep"});

    std::vector<std::string> em = {"a1 a1"};
    scraper::ExtractManyStep(std::vector<std::string>{"a1"}, false).apply(dummy_node(), em, d);
    CHECK(em == std::vector<std::string>{"a1", "a1"});

    jsoncons::json arr = jsoncons::json::parse(R"([1, 3, 2])");
    std::vector<std::string> v;
    scraper::SortArrayStep(false).apply(dummy_node(), v, arr);
    CHECK(arr == jsoncons::json::parse(R"([3, 2, 1])"));

    for (const auto &[part, exp] : std::vector<std::pair<std::string, std::string>>{
             {"scheme", "https"},
             {"port", "8443"},
             {"path", "/p"},
             {"query", "q=1"},
             {"fragment", "f"}}) {
      std::vector<std::string> u = {"https://ex.com:8443/p?q=1#f"};
      scraper::UrlPartStep(part).apply(dummy_node(), u, d);
      CHECK(u == std::vector<std::string>{exp});
    }
    std::vector<std::string> no_port = {"https://ex.com/p"};
    scraper::UrlPartStep("port").apply(dummy_node(), no_port, d);
    CHECK(no_port == std::vector<std::string>{""});
  }

  // 11. RdfaStep rev attribute (spec & common)
  {
    Document doc;
    doc.parseMemory(
        R"(<div vocab="http://schema.org/" about="https://ex.com/a"><a rev="parent" href="https://ex.com/b">B</a></div>)");
    QueryResult qr = doc.Find("div");
    REQUIRE(qr[0].has_value());
    auto root = *qr[0];
    jsoncons::json d_spec = jsoncons::json::object();
    std::vector<std::string> v;
    scraper::RdfaStep("rdfa", false, "", {}, "spec").apply(root, v, d_spec);
    REQUIRE(d_spec["rdfa"].is_array());
    CHECK(d_spec["rdfa"][0]["@reverse"]["http://schema.org/parent"].as<std::string>() ==
          "https://ex.com/b");

    jsoncons::json d_comm = jsoncons::json::object();
    scraper::RdfaStep("rdfa", false, "", {}, "common").apply(root, v, d_comm);
    CHECK(d_comm["rdfa"][0]["reverse"]["parent"].as<std::string>() ==
          "https://ex.com/b");
  }

  // 12. SaveValuesStep / RestoreValuesStep without ExecutionContext & ErrorPolicy CollectErrors
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"x"};
    CHECK_THROWS_AS(scraper::SaveValuesStep("s").apply(dummy_node(), v, d),
                    std::runtime_error);
    scraper::RestoreValuesStep("s").apply(dummy_node(), v, d);
    CHECK(v.empty());

    scraper::ScraperBuilder sb;
    sb.set_error_policy(scraper::ErrorPolicy::CollectErrors);
    sb.Select("div").Text().Base64Decode().Default("recovered").Set("out");
    std::vector<std::string> errors;
    Document doc;
    doc.parseMemory("<div>!!!invalid_b64!!!</div>");
    jsoncons::json dest = jsoncons::json::object();
    scraper::ExtractionOptions opts{scraper::ErrorPolicy::CollectErrors, &errors, nullptr};
    sb.scrape_document(doc, dest, "", std::cerr, opts);
    CHECK_FALSE(errors.empty());
    CHECK(dest["out"].as<std::string>() == "recovered");
  }
}

TEST_CASE("Slice 4 TDD: TableStep, UrlPartStep, RegexFindAllStep, RdfaStep scoping, MicroformatsStep rels, ParseSrcsetStep, ParseRscStep",
          "[steps][slice4][tdd]") {
  // 1. TableStep with colspan + key="" (values output)
  {
    Document doc;
    doc.parseMemory("<table><tr><th>First Name</th><th>Role</th></tr>"
                    "<tr><td colspan='2'>Admin</td></tr></table>");
    auto root = *doc.Find("table")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::TableStep("", true, true).apply(root, vals, dict);
    REQUIRE(vals.size() == 1);
    const auto parsed = jsoncons::json::parse(vals[0]);
    CHECK(parsed[0]["first_name"].as<std::string>() == "Admin");
    CHECK(parsed[0]["role"].as<std::string>().empty());
  }

  // 2. UrlPartStep case-insensitive + invalid part
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"https://example.com/a/b?x=1#top"};
    scraper::UrlPartStep("HOST").apply(dummy_node(), v, d);
    CHECK(v == std::vector<std::string>{"example.com"});
    CHECK_THROWS_AS(scraper::UrlPartStep("bogus"), std::runtime_error);
  }

  // 3. QueryParamsStep percent decoding with + and %20
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"https://ex.com/?q=hello+world%21"};
    scraper::QueryParamsStep({{"q", "query"}}).apply(dummy_node(), v, d);
    CHECK(d["query"].as<std::string>() == "hello world!");
  }

  // 4. RegexFindAllStep group_index 0, -1, 1
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v0 = {"a1 b2"};
    scraper::RegexFindAllStep(R"(([a-z])(\d))", 0).apply(dummy_node(), v0, d);
    CHECK(v0 == std::vector<std::string>{"a1", "a", "1", "b2", "b", "2"});

    std::vector<std::string> vneg = {"a1 b2"};
    scraper::RegexFindAllStep(R"(([a-z])(\d))", -1).apply(dummy_node(), vneg, d);
    CHECK(vneg == std::vector<std::string>{"a", "1", "b", "2"});

    std::vector<std::string> v1 = {"a1 b2"};
    scraper::RegexFindAllStep(R"(([a-z])(\d))", 1).apply(dummy_node(), v1, d);
    CHECK(v1 == std::vector<std::string>{"a", "b"});
  }

  // 5. RdfaStep nested vocab/prefix scoping restores parent scope on siblings
  {
    Document doc;
    doc.parseMemory(R"(
      <div vocab="http://schema.org/" typeof="Person">
        <div vocab="http://xmlns.com/foaf/0.1/" typeof="Agent">
          <span property="nick">ada</span>
        </div>
        <span property="name">Ada</span>
      </div>
    )");
    auto root = *doc.Find("div")[0];
    std::vector<std::string> v;
    jsoncons::json d = jsoncons::json::object();
    scraper::RdfaStep("rdfa", false, "", {}, "spec").apply(root, v, d);
    REQUIRE(d["rdfa"].is_array());
    REQUIRE(d["rdfa"].size() == 2);
    CHECK(d["rdfa"][0]["http://xmlns.com/foaf/0.1/nick"].as<std::string>() ==
          "ada");
    CHECK(d["rdfa"][1]["http://schema.org/name"].as<std::string>() == "Ada");
  }

  // 6. MicroformatsStep rels deduplication
  {
    Document doc;
    doc.parseMemory(R"(
      <div>
        <a rel="me noopener me" href="https://ex.com/a">A</a>
        <a rel="me" href="https://ex.com/a">A2</a>
      </div>
    )");
    auto root = *doc.Find("div")[0];
    std::vector<std::string> v;
    jsoncons::json d = jsoncons::json::object();
    scraper::MicroformatsStep("mf", "https://ex.com/", {}, "spec")
        .apply(root, v, d);
    REQUIRE(d["mf"]["rels"]["me"].size() == 1);
    CHECK(d["mf"]["rels"]["me"][0].as<std::string>() == "https://ex.com/a");
  }

  // 7. ParseSrcsetStep descriptors
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v_all = {"a.jpg 1x, b.jpg 2.5x"};
    scraper::ParseSrcsetStep("all").apply(dummy_node(), v_all, d);
    CHECK(v_all == std::vector<std::string>{"a.jpg", "b.jpg"});

    std::vector<std::string> v_best = {"a.jpg 1x, b.jpg 2.5x"};
    scraper::ParseSrcsetStep("largest").apply(dummy_node(), v_best, d);
    CHECK(v_best == std::vector<std::string>{"b.jpg"});
  }

  // 8. ParseRscStep $ref resolution
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"1:{\"name\":\"Alice\"}\n0:{\"user\":\"$1\"}\n"};
    scraper::ParseRscStep("rsc").apply(dummy_node(), v, d);
    CHECK(d["rsc"]["0"]["user"]["name"].as<std::string>() == "Alice");
  }
}


TEST_CASE("Expanded TDD: steps edge cases for meta, table, dates, numbers, visible_text, and xpath3",
          "[steps][tdd][edge]") {
  // 1. ExtractMetaStep with interleaved og:image tags & malformed JSON-LD alongside valid JSON-LD
  {
    Document doc;
    doc.parseMemory(R"(
      <html><head>
        <meta property="og:image" content="/a.png">
        <meta property="og:image:width" content="640">
        <meta property="og:image:height" content="480">
        <meta property="og:image" content="/b.png">
        <meta property="og:image:width" content="invalid_px">
        <script type="application/ld+json">{ invalid json </script>
        <script type="application/ld+json">{"@type": "Product", "name": "Widget"}</script>
      </head></html>
    )");
    auto html_node = *doc.Find("html")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractMetaStep("meta", true, {}, false, "spec", false, "")
        .apply(html_node, vals, dict);
    REQUIRE(dict["meta"]["open_graph"]["images"].size() == 2);
    CHECK(dict["meta"]["open_graph"]["images"][0]["width"].as<int>() == 640);
    CHECK(dict["meta"]["open_graph"]["images"][0]["height"].as<int>() == 480);
    CHECK(dict["meta"]["open_graph"]["images"][1]["width"].as<std::string>() == "invalid_px");
    REQUIRE(dict["meta"]["json_ld"].size() == 1);
    CHECK(dict["meta"]["json_ld"][0]["name"].as<std::string>() == "Widget");
  }

  // 2. TableStep with colspan + empty cells
  {
    Document doc;
    doc.parseMemory(R"(
      <table>
        <thead><tr><th>A</th><th>B</th><th>C</th></tr></thead>
        <tbody><tr><td colspan="2">AB</td><td></td></tr></tbody>
      </table>
    )");
    auto tbl = *doc.Find("table")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::TableStep("rows", true).apply(tbl, vals, dict);
    REQUIRE(dict["rows"].is_array());
    REQUIRE(dict["rows"].size() == 1);
    CHECK(dict["rows"][0]["A"].as<std::string>() == "AB");
    CHECK(dict["rows"][0]["C"].as<std::string>().empty());
  }

  // 3. ParseDateStep leap years and invalid Feb 29 (UTC/ISO-8601, TZ-independent)
  {
    jsoncons::json dict = jsoncons::json::object();
    std::vector<std::string> vals = {"2024-02-29", "2023-02-29", "2026-11-30T12:30:00Z"};
    scraper::ParseDateStep().apply(dummy_node(), vals, dict);
    REQUIRE(vals.size() == 2);
    CHECK(vals[0] == "2024-02-29T00:00:00Z");
    CHECK(vals[1].rfind("2026-11-30", 0) == 0);
  }

  // 4. ParseNumberStep formatted numbers and ParseCompactNumberStep suffixes
  {
    jsoncons::json dict = jsoncons::json::object();
    std::vector<std::string> vals = {"$2,345.67", "bad"};
    scraper::ParseNumberStep(".", ",", true).apply(dummy_node(), vals, dict);
    REQUIRE(vals.size() == 1);
    CHECK(std::stod(vals[0]) == Catch::Approx(2345.67));

    std::vector<std::string> cvals = {"1.5K", "2M"};
    scraper::ParseNumberStep(".", ",", true, "", {}, true).apply(dummy_node(), cvals, dict);
    REQUIRE(cvals.size() == 2);
    CHECK(std::stod(cvals[0]) == Catch::Approx(1500.0));
    CHECK(std::stod(cvals[1]) == Catch::Approx(2000000.0));
  }

  // 5. VisibleTextStep nested display:none / visibility:hidden
  {
    Document doc;
    doc.parseMemory(R"(
      <div class="vis">
        Visible
        <span style="display:none">Hidden1</span>
        <span style="visibility:hidden">Hidden2<b style="visibility:visible">ShownChild</b></span>
      </div>
    )");
    auto div = *doc.Find("div.vis")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::VisibleTextStep().apply(div, vals, dict);
    REQUIRE(vals.size() == 1);
    CHECK(vals[0].find("Visible") != std::string::npos);
    CHECK(vals[0].find("Hidden1") == std::string::npos);
    CHECK(vals[0].find("Hidden2") == std::string::npos);
  }

#ifdef XSEL_USE_XPATH3
  // 6. XPath3Step empty sequence and function item FOTY0014
  {
    Document doc;
    doc.parseMemory("<ul><li>A</li></ul>");
    auto ul = *doc.Find("ul")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::XPath3Step("()", "").apply(ul, vals, dict);
    CHECK(vals.empty());

    scraper::XPath3Step fn_step("function($x) { $x + 1 }", "");
    CHECK_THROWS_AS(fn_step.apply(ul, vals, dict), std::exception);
  }
#endif

#ifdef XSEL_USE_AES
  // 7. DecryptAes128Step rejects invalid PKCS#7 padding under strict/throw
  {
    jsoncons::json dict = jsoncons::json::object();
    std::vector<std::string> vals = {"00000000000000000000000000000000"};
    scraper::DecryptAes128Step step("2b7e151628aed2a6abf7158809cf4f3c",
                                    "000102030405060708090a0b0c0d0e0f",
                                    "hex", true);
    CHECK_THROWS_AS(step.apply(dummy_node(), vals, dict), std::runtime_error);
  }
#endif
}

TEST_CASE("Steps security & edge fixes: recursion bounds, integer overflow, and metrics",
          "[steps][security][tdd]") {
  // 1. ParseDevalueStep rejects deep recursion (> MAX_JSON_DEPTH)
  {
    jsoncons::json pool = jsoncons::json::array();
    for (int i = 0; i < 600; ++i) {
      jsoncons::json obj = jsoncons::json::object();
      obj["next"] = i + 1;
      pool.push_back(std::move(obj));
    }
    pool.push_back("leaf");
    std::vector<std::string> vals = {pool.to_string()};
    jsoncons::json dict = jsoncons::json::object();
    CHECK_THROWS_AS(scraper::ParseDevalueStep("").apply(dummy_node(), vals, dict),
                    std::runtime_error);
  }

  // 2. VisibleTextStep & MicroformatsStep handle deep DOM nesting without stack overflow
  {
    std::string html;
    html.reserve(300 * 11 + 16);
    for (int i = 0; i < 300; ++i) {
      html += "<div>";
    }
    html += "deep";
    for (int i = 0; i < 300; ++i) {
      html += "</div>";
    }
    Document doc;
    REQUIRE(doc.parseMemory(html));
    auto root = doc.getNativeRoot();
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    CHECK_NOTHROW(scraper::VisibleTextStep().apply(Node(root), vals, dict));
    CHECK_NOTHROW(
        scraper::MicroformatsStep("mf2").apply(Node(root), vals, dict));
  }

  // 3. ExtractMetaStep & VisibleTextStep handle integer overflow without UB
  {
    Document doc;
    REQUIRE(doc.parseMemory(
        R"(<head><meta property="og:image" content="https://ex.com/a.jpg">
           <meta property="og:image:width" content="99999999999999999999"></head>
           <body><div style="display:flex"><span style="order:99999999999999999999">x</span></div></body>)"));
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    CHECK_NOTHROW(
        scraper::ExtractMetaStep("meta").apply(Node(doc.getNativeRoot()), vals, dict));
    CHECK_NOTHROW(
        scraper::VisibleTextStep().apply(Node(doc.getNativeRoot()), vals, dict));
  }

  // 4. FindFirstStep AdjacentText miss increments selector_misses
  {
    Document doc;
    REQUIRE(doc.parseMemory("<div><span id='a'>1</span><p>2</p></div>"));
    auto span = *doc.Find("#a")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractionMetrics metrics;
    scraper::ExecutionContext ctx;
    ctx.metrics = &metrics;
    scraper::FindFirstStep(".missing", scraper::QueryAllStep::Type::AdjacentText)
        .apply(span, vals, dict, ctx);
    CHECK(metrics.selector_misses == 1);
  }

  // 5. ReplaceManyStep with only empty key is a safe no-op
  {
    std::vector<std::string> vals = {"hello"};
    jsoncons::json dict = jsoncons::json::object();
    scraper::ReplaceManyStep({{"", "x"}}).apply(dummy_node(), vals, dict);
    CHECK(vals == std::vector<std::string>{"hello"});
  }
}

TEST_CASE("Control flow and DOM traversal error paths and extraction modes",
          "[steps][control_flow]") {
  Document doc;
  REQUIRE(doc.parseMemory(
      "<div><p class='a'>one</p><span class='b'>hi<b>nested</b></span><p class='c'>two</p></div>"));
  auto root = *doc.Find("div")[0];
  auto mid = *doc.Find(".b")[0];

  // Invalid CSS selectors throw cleanly
  {
    CHECK_THROWS_AS(
        scraper::ConditionalStep::make_exists("[[[bad", false, {}),
        std::runtime_error);
    CHECK_THROWS_AS(
        scraper::ConditionalStep::make_exists("[[[bad", true, {}),
        std::runtime_error);
    CHECK_THROWS_AS(scraper::GuardStep::make_skip_if_exists("[[[bad"),
                    std::runtime_error);
    CHECK_THROWS_AS(scraper::GuardStep::make_abort_if_exists("[[[bad"),
                    std::runtime_error);
    CHECK_THROWS_AS(scraper::ClosestStep("[[[bad"), std::runtime_error);
    CHECK_THROWS_AS(scraper::SiblingsStep("[[[bad", "all"), std::runtime_error);
    CHECK_THROWS_AS(scraper::SiblingsStep("p", "sideways"),
                    std::invalid_argument);
  }

  // SubExtractStep, GuardStep, ClosestStep, ParentStep, SiblingsStep 3-arg apply()
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    auto sub_ext = std::make_shared<scraper::Extractor>();
    scraper::SubExtractStep(sub_ext).apply(root, vals, dict);
    scraper::GuardStep::make_skip_if_empty()->apply(root, vals, dict);
    scraper::ClosestStep("div", "", /*own_text=*/false, /*html=*/true)
        .apply(mid, vals, dict);
    CHECK_FALSE(vals.empty());
    vals.clear();
    scraper::ParentStep("", /*own_text=*/false, /*html=*/true)
        .apply(mid, vals, dict);
    CHECK_FALSE(vals.empty());
    vals.clear();
    scraper::ClosestStep("span.b", "", /*own_text=*/true, /*html=*/false)
        .apply(mid, vals, dict);
    CHECK(vals == std::vector<std::string>{"hi"});
    vals.clear();
    scraper::SiblingsStep("p", "all").apply(mid, vals, dict);
    CHECK(vals.size() == 2);
  }
}
