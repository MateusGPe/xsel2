#include "scraper/dsl_parser.hpp"
#include "cli/cli_common.hpp"
#include <catch2/matchers/catch_matchers_all.hpp>
#include "scraper/scraper.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>

TEST_CASE("Hardening: copied ScraperBuilder does not share mutable Extractor state",
          "[scraper][hardening]") {
  scraper::ScraperBuilder s1;
  s1.Select("h1").Text();

  scraper::ScraperBuilder s2 = s1;
  s1.Lower().Set("title");
  s2.Upper().Set("title");

  const std::string html = "<h1>Hello</h1>";
  const auto r1 = s1.scrape_from_string(html);
  const auto r2 = s2.scrape_from_string(html);
  CHECK(r1["title"].as<std::string>() == "hello");
  CHECK(r2["title"].as<std::string>() == "HELLO");
}

TEST_CASE("Phase 2 Scraper: finalize always runs even on 0-match last select, and Include composes scrapers",
          "[scraper][phase2]") {
  scraper::ScraperBuilder base;
  base.Select("h1").Text().Squish().Set("title");

  scraper::ScraperBuilder child;
  child.Include(base)
      .Select(".optional-missing")
      .Text()
      .Set("opt")
      .Finalize({
          std::make_shared<scraper::CoalesceKeysStep>(
              std::vector<scraper::CoalesceKeysStep::Rule>{
                  {"final_title", {"opt", "title"}}},
              true),
      });

  // Copy constructor preserves finalize_steps_
  scraper::ScraperBuilder copy = child;
  const auto out = copy.scrape_from_string("<h1>  Hello   World </h1>");
  CHECK(out["final_title"].as<std::string>() == "Hello World");
  CHECK_FALSE(out.contains("title"));
}

TEST_CASE("Scraper rejects invalid CSS selectors at build time", "[scraper][edge]") {
  // Selectors are compiled eagerly, so the error surfaces from the builder
  // itself, independent of the ErrorPolicy.
  for (const char *sel : {"div[", "((", "div >> p", "[=x]", ":nth-child("}) {
    INFO("selector='" << sel << "'");
    scraper::ScraperBuilder sb;
    sb.set_error_policy(scraper::ErrorPolicy::CollectErrors);
    CHECK_THROWS_AS(sb.Select(sel), std::exception);
    CHECK_THROWS_AS(sb.Find(sel), std::exception);
  }

  // An empty selector is accepted and matches the whole document.
  scraper::ScraperBuilder empty_sel;
  empty_sel.Select("").Text().Squish().Set("v");
  CHECK(empty_sel.scrape_from_string("<div><p>x</p></div>")["v"].as<std::string>() == "x");
}

TEST_CASE("Scraper survives corrupt, binary, and degenerate documents",
          "[scraper][edge]") {
  scraper::ScraperBuilder sb;
  sb.Select("p").Text().Squish().Set("p");

  const std::string inputs[] = {
      "",
      "   \n\t ",
      "<",
      "<<<>>>",
      "<p>unterminated <b",
      "<p>&bogus; &#xZZ; &#99999999;</p>",
      std::string("<p>nul\0byte</p>", 15),
      "<p>\xFF\xFE bad utf8 \xC3</p>",
      "<?xml version=\"1.0\"?><root><p>xml</p></root>",
      "<p>a</p></p></div>",
  };
  for (const auto &in : inputs) {
    INFO("input size=" << in.size());
    CHECK_NOTHROW((void)sb.scrape_from_string(in));
  }

  const auto xml = sb.scrape_from_string("<?xml version=\"1.0\"?><root><p>xml</p></root>");
  REQUIRE(xml.contains("p"));
  CHECK(xml["p"].as<std::string>() == "xml");

  // Deeply nested document must not overflow the stack
  std::string deep;
  for (int i = 0; i < 5000; ++i) deep += "<div>";
  deep += "<p>deep</p>";
  CHECK_NOTHROW((void)sb.scrape_from_string(deep));
}

TEST_CASE("Scraper XPath 1.0 steps: invalid expressions and namespaces", "[scraper][xpath][edge]") {
  const std::string html = R"(<ul><li data-id="1">a</li><li data-id="2">b</li></ul>)";

  scraper::ScraperBuilder ok;
  ok.Select("ul").XPath(".//li/@data-id").Set("ids");
  const auto res = ok.scrape_from_string(html);
  REQUIRE(res.contains("ids"));

  for (const char *expr : {"///", "[[[", "//li[", "count(", "//li[@]"}) {
    INFO("xpath=" << expr);
    scraper::ScraperBuilder sb;
    sb.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    bool threw = false;
    try {
      sb.Select("ul").XPath(expr).Set("x");
      (void)sb.scrape_from_string(html);
    } catch (const std::exception &) {
      threw = true;
    }
    CHECK(threw);
  }

  // Valid expression with no matches yields no key rather than an error
  scraper::ScraperBuilder none;
  none.Select("ul").XPath(".//nonexistent").Set("x");
  const auto none_out = none.scrape_from_string(html);
  CHECK_FALSE(none_out.contains("x"));
}

TEST_CASE("Scraper nested Select scopes and empty-result merge", "[scraper][merge][edge]") {
  const std::string html = R"(
    <div class="o"><div class="i"><span>1</span></div><div class="i"><span>2</span></div></div>
    <div class="o"></div>)";
  scraper::ScraperBuilder sb;
  sb.Select(".o", "outer").Select(".i", "inner").Find("span").Set("v");
  jsoncons::json out;
  REQUIRE_NOTHROW(out = sb.scrape_from_string(html));
  // The innermost Select owns the output key; the empty second ".o" adds nothing.
  CHECK(out == jsoncons::json::parse(R"({"inner":[{"v":"1"},{"v":"2"}]})"));
}

TEST_CASE("cli_common run_dsl_scrapers selects, merges, and rejects scrapers",
          "[cli][scraper][edge]") {
  using xsel::cli::run_dsl_scrapers;
  scraper::dsl::DslParser parser;
  const std::string html = "<h1>Title</h1><p>Body</p>";

  // No scrapers at all
  absl::flat_hash_map<std::string, scraper::ScraperBuilder> none;
  CHECK_THROWS_WITH(run_dsl_scrapers(none, "", html),
                    "No scrapers found in DSL file.");

  auto scrapers = parser.parse(R"(
    a := Scraper().select("h1").text().set("h");
    b := Scraper().select("p").text().set("p");
  )");
  REQUIRE(scrapers.size() == 2);

  // Named scraper runs only itself
  CHECK(run_dsl_scrapers(scrapers, "a", html) ==
        jsoncons::json::parse(R"({"h":"Title"})"));
  // Unknown name
  CHECK_THROWS_WITH(run_dsl_scrapers(scrapers, "missing", html),
                    "Scraper 'missing' not found.");
  // Unnamed with several scrapers: results keyed by scraper name
  CHECK(run_dsl_scrapers(scrapers, "", html) ==
        jsoncons::json::parse(R"({"a":{"h":"Title"},"b":{"p":"Body"}})"));

  // Single scraper: result returned unwrapped, also for empty / corrupt HTML
  // DslParser::parse() clears state across calls, so a dedicated instance is clear.
  scraper::dsl::DslParser fresh;
  auto one = fresh.parse(R"(only := Scraper().select("h1").text().set("h");)");
  REQUIRE(one.size() == 1);
  CHECK(run_dsl_scrapers(one, "", html) == jsoncons::json::parse(R"({"h":"Title"})"));
  CHECK(run_dsl_scrapers(one, "", "") == jsoncons::json::object());
  CHECK_NOTHROW((void)run_dsl_scrapers(one, "", "<h1>unclosed <b"));
}

TEST_CASE("Scraper ExtractionMetrics, strict_js, and structured parser telemetry",
          "[scraper][metrics][strict]") {
  // 1. JS block hit + parse_js + bytes_scanned
  scraper::ScraperBuilder ok_sb;
  ok_sb.Select("script").Text().JsBlock("window.__STATE__ =").ParseJs("state");
  const auto ok_res = ok_sb.scrape_from_string(
      R"(<script>window.__STATE__ = {a: 1, b: "ok"};</script>)");
  CHECK(ok_res["state"]["a"].as<int64_t>() == 1);
  CHECK(ok_sb.metrics().js_block_attempts == 1);
  CHECK(ok_sb.metrics().js_block_hits == 1);
  CHECK(ok_sb.metrics().js_block_prefix_misses == 0);
  CHECK(ok_sb.metrics().parse_js_attempts == 1);
  CHECK(ok_sb.metrics().bytes_scanned > 0);
  CHECK(ok_sb.metrics().to_json()["js_block_hits"].as<size_t>() == 1);

  // 2. Prefix miss + unbalanced block metrics in non-strict mode
  scraper::ScraperBuilder miss_sb;
  miss_sb.Select("script").Text().JsBlock("window.__STATE__ =").ParseJs("state");
  (void)miss_sb.scrape_from_string("<script>var other = 1;</script>");
  CHECK(miss_sb.metrics().js_block_prefix_misses == 1);
  CHECK(miss_sb.metrics().js_block_hits == 0);

  (void)miss_sb.scrape_from_string("<script>window.__STATE__ = {a: 1</script>");
  CHECK(miss_sb.metrics().js_block_unbalanced == 1);
  CHECK(miss_sb.metrics().js_block_prefix_misses == 0); // reset per document

  // 3. strict_js + CollectErrors surfaces silent degradation
  miss_sb.set_strict_js(true);
  miss_sb.set_error_policy(scraper::ErrorPolicy::CollectErrors);
  (void)miss_sb.scrape_from_string("<script>var shifted_marker = {a: 1};</script>");
  REQUIRE(miss_sb.errors().size() == 2);
  CHECK(miss_sb.errors()[0].find("prefix not found") != std::string::npos);
  CHECK(miss_sb.errors()[1].find("no input values") != std::string::npos);

  // 4. Non-strict json_parse, csv_parse, and parse_devalue failure counters
  scraper::ScraperBuilder parse_sb;
  parse_sb.Select("div.j").Text().JsonParse("j", {}, /*strict=*/false);
  parse_sb.Select("div.c").Text().CsvParse("c", {}, /*strict=*/false);
  parse_sb.Select("div.d").Text().ParseDevalue("d", /*strict=*/false);
  const auto p_res = parse_sb.scrape_from_string(
      "<div class='j'>{bad json</div>"
      "<div class='c'>\"b\"c,d</div>"
      "<div class='d'>not_devalue_json</div>");
  CHECK_FALSE(p_res.contains("j"));
  CHECK(parse_sb.metrics().json_parse_failures == 1);
  CHECK(parse_sb.metrics().csv_parse_failures == 1);
  CHECK(parse_sb.metrics().structured_parse_failures == 1);

  // 5. Resource caps discard partial output in non-strict mode
  scraper::ScraperBuilder cap_sb;
  cap_sb.set_max_digger_tokens(4);
  cap_sb.Select("script").Text().ParseJs("state");
  const auto cap_res = cap_sb.scrape_from_string(
      "<script>{a: 1, b: 2, c: 3, d: 4, e: 5}</script>");
  CHECK_FALSE(cap_res.contains("state"));
  CHECK(cap_sb.metrics().parse_js_limit_exceeded == 1);
}

TEST_CASE("Expanded telemetry: context propagation, selectors, xpath, dict misses, step errors",
          "[scraper][metrics]") {
  // 1. SubExtractStep (each) propagates metrics, strict_js, and token limits
  {
    scraper::ScraperBuilder sb;
    sb.Select("div.card")
        .Each("script", "data",
              {
                  std::make_shared<scraper::TextStep>(),
                  std::make_shared<scraper::BlockSeekerStep>("window.D=", false),
                  std::make_shared<scraper::ParseStep>("", false),
              });
    const auto res = sb.scrape_from_string(
        "<div class='card'><script>window.D={x:1};</script></div>"
        "<div class='card'><script>var nope=1;</script></div>");
    CHECK(res["data"]["x"].as<int64_t>() == 1);
    CHECK(sb.metrics().js_block_attempts == 2);
    CHECK(sb.metrics().js_block_hits == 1);
    CHECK(sb.metrics().js_block_prefix_misses == 1);
    CHECK(sb.metrics().parse_js_attempts == 1);
    // Extractor("div.card") hit (1) + sub Extractor("script") x2 hits (2) = 3
    CHECK(sb.metrics().selector_attempts == 3);
    CHECK(sb.metrics().selector_misses == 0);
  }

  // 2. JsonTransformStep receives ExecutionContext in Extractor and finalize
  {
    struct CtxProbeTransform final : public scraper::JsonTransformStep {
      jsoncons::json transform(const jsoncons::json &input,
                               scraper::ExecutionContext &ctx) const override {
        ctx.inc(&scraper::ExtractionMetrics::dict_key_misses, 2);
        return input;
      }
    };
    scraper::ScraperBuilder sb;
    sb.Select("h1").Text().Set("title");
    sb.set_finalize_steps({std::make_shared<CtxProbeTransform>()});
    (void)sb.scrape_from_string("<h1>Hello</h1>");
    CHECK(sb.metrics().dict_key_misses == 2);
  }

  // 3. Selector telemetry: Extractor, Find, FindAll, ExtractFields, WhenExists, SkipIfExists
  //    and internal select_css probes (ExtractMetaStep) must NOT pollute selector counters.
  {
    scraper::FieldSpec f1;
    f1.key = "a";
    f1.selector_str = "p.present";
    scraper::FieldSpec f2;
    f2.key = "b";
    f2.selector_str = "p.absent";

    scraper::ScraperBuilder sb;
    sb.Select("div.missing").Text().Set("nope"); // Extractor miss
    sb.Select("div.root")
        .Find("span.hit")
        .Find("span.miss")
        .FindAll("li.none")
        .ExtractFields({f1, f2})
        .WhenExists("em.nope", {})
        .SkipIfExists("strong.nope")
        .ExtractMeta("meta");
    (void)sb.scrape_from_string(
        "<div class='root'><span class='hit'>ok</span><p class='present'>v</p></div>");
    // Expected selector attempts:
    // - Extractor("div.missing"): 1 attempt, 1 miss
    // - Extractor("div.root"): 1 attempt, 0 miss
    // - Find("span.hit"): 1 attempt, 0 miss
    // - Find("span.miss"): 1 attempt, 1 miss
    // - FindAll("li.none"): 1 attempt, 1 miss
    // - ExtractFields (2 specs): 2 attempts, 1 miss (p.absent)
    // - WhenExists("em.nope"): 1 attempt, 1 miss
    // - SkipIfExists("strong.nope"): 1 attempt, 1 miss
    // - ExtractMeta internal select_css probes: 0
    CHECK(sb.metrics().selector_attempts == 9);
    CHECK(sb.metrics().selector_misses == 6);
  }

  // 4. XPath telemetry: attempts, misses, and errors
  {
    scraper::ScraperBuilder sb;
    sb.set_error_policy(scraper::ErrorPolicy::CollectErrors);
    sb.Select("div")
        .XPath(".//p")       // hit
        .XPath(".//missing") // miss
        .XPath("///bad[");   // error
    (void)sb.scrape_from_string("<div><p>hi</p></div>");
    CHECK(sb.metrics().xpath_attempts == 3);
    CHECK(sb.metrics().xpath_misses == 1);
    CHECK(sb.metrics().xpath_errors == 1);
    CHECK(sb.metrics().step_errors == 1);
  }

  // 5. Dict key misses: explicit lookups vs CoalesceKeysStep fallback probes
  {
    scraper::ScraperBuilder sb;
    sb.Select("h1").Text().Set("title");
    sb.Restore("missing_slot");                  // +1 dict_key_misses
    sb.JsonDump(false, 2, "missing_src");        // +1 dict_key_misses
    sb.ZipKeys("missing_k", "missing_v", "zip"); // +1 dict_key_misses
    // First rule hits on fallback "title" -> 0 misses; second rule misses all -> +1 miss
    sb.CoalesceKeys({{"out_ok", {"a", "b", "title"}}, {"out_miss", {"x", "y"}}});
    (void)sb.scrape_from_string("<h1>Hello</h1>");
    CHECK(sb.metrics().dict_key_misses == 4);
  }

  // 6. to_json() and add() cover all new counters
  {
    scraper::ExtractionMetrics m;
    m.selector_attempts = 3;
    m.selector_misses = 1;
    m.xpath_attempts = 2;
    m.xpath_misses = 1;
    m.xpath_errors = 1;
    m.dict_key_misses = 4;
    m.step_errors = 2;

    scraper::ExtractionMetrics agg;
    agg.add(m);
    const auto j = agg.to_json();
    CHECK(j["selector_attempts"].as<size_t>() == 3);
    CHECK(j["selector_misses"].as<size_t>() == 1);
    CHECK(j["xpath_attempts"].as<size_t>() == 2);
    CHECK(j["xpath_misses"].as<size_t>() == 1);
    CHECK(j["xpath_errors"].as<size_t>() == 1);
    CHECK(j["dict_key_misses"].as<size_t>() == 4);
    CHECK(j["step_errors"].as<size_t>() == 2);
  }
}

TEST_CASE("Slice 3 TDD: Scraper copy semantics, finalize ErrorPolicy, and Each selector validation",
          "[scraper][slice3][tdd]") {
  // Copy constructor and copy assignment preserve extractors and config independently
  scraper::ScraperBuilder orig;
  orig.Select("h1").Text().Set("title");
  orig.set_error_policy(scraper::ErrorPolicy::CollectErrors);
  orig.set_strict_js(true);
  orig.set_max_scan_bytes(4096);
  orig.set_max_digger_tokens(512);

  scraper::ScraperBuilder copy_ctor(orig);
  copy_ctor.Select("p").Text().Set("body");
  scraper::ScraperBuilder copy_assign;
  copy_assign = orig;

  const auto r_orig = orig.scrape_from_string("<h1>Hi</h1><p>Body</p>");
  const auto r_ctor = copy_ctor.scrape_from_string("<h1>Hi</h1><p>Body</p>");
  const auto r_assign = copy_assign.scrape_from_string("<h1>Hi</h1><p>Body</p>");
  CHECK(r_orig.contains("title"));
  CHECK_FALSE(r_orig.contains("body"));
  CHECK(r_ctor.contains("title"));
  CHECK(r_ctor.contains("body"));
  CHECK(r_assign.contains("title"));
  CHECK_FALSE(r_assign.contains("body"));
  CHECK(copy_assign.strict_js());
  CHECK(copy_assign.max_scan_bytes() == 4096);
  CHECK(copy_assign.max_digger_tokens() == 512);

  // Finalize step ErrorPolicy::CollectErrors and ThrowOnError
  scraper::ScraperBuilder fin_collect;
  fin_collect.Select("h1").Text().Set("title");
  fin_collect.JmesPath("a."); // invalid expression in finalize
  fin_collect.set_error_policy(scraper::ErrorPolicy::CollectErrors);
  (void)fin_collect.scrape_from_string("<h1>Hi</h1>");
  CHECK(fin_collect.metrics().step_errors == 1);
  REQUIRE(fin_collect.errors().size() == 1);
  CHECK(fin_collect.errors()[0].find("Extractor error (finalize):") !=
        std::string::npos);

  scraper::ScraperBuilder fin_throw;
  fin_throw.Select("h1").Text().Set("title");
  fin_throw.JmesPath("a.");
  fin_throw.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  CHECK_THROWS_AS(fin_throw.scrape_from_string("<h1>Hi</h1>"), std::exception);
  CHECK(fin_throw.metrics().step_errors == 1);

  // Each validates CSS selector
  scraper::ScraperBuilder bad_each;
  CHECK_THROWS_AS(bad_each.Each("div[invalid", "x", {}), std::runtime_error);
}


TEST_CASE("Expanded TDD: ScraperBuilder multi-select merge, CollectErrors, caps, and missing file",
          "[scraper][tdd][edge]") {
  // Multiple select blocks with colliding top-level keys combine into an array
  scraper::ScraperBuilder sb;
  sb.Select("h1").Text().Set("meta.title");
  sb.Select("p.author").Text().Set("meta.author");
  const auto out = sb.scrape_from_string("<h1>Title</h1><p class='author'>Ada</p>");
  REQUIRE(out.is_array());
  REQUIRE(out.size() == 2);
  CHECK(out[0]["meta"]["title"].as<std::string>() == "Title");
  CHECK(out[1]["meta"]["author"].as<std::string>() == "Ada");

  // CollectErrors accumulates across multiple selectors
  scraper::ScraperBuilder err_sb;
  err_sb.set_error_policy(scraper::ErrorPolicy::CollectErrors);
  err_sb.Select("div").JmesPath("bad.");
  err_sb.Select("span").JsonPath("$[invalid");
  (void)err_sb.scrape_from_string("<div>a</div><span>b</span>");
  CHECK(err_sb.errors().size() == 2);
  CHECK(err_sb.metrics().step_errors == 2);

  // scrape_from_file on nonexistent path returns empty object without throwing
  scraper::ScraperBuilder file_sb;
  file_sb.Select("h1").Text().Set("title");
  const auto missing = file_sb.scrape_from_file("nonexistent_xsel2_test_file_12345.html");
  CHECK(missing.is_object());
  CHECK(missing.empty());

  // max_scan_bytes truncates JS block scanning
  scraper::ScraperBuilder cap_sb;
  cap_sb.set_max_scan_bytes(16);
  cap_sb.Select("script").Text().JsBlock("window.X = {", "};").Set("x");
  const std::string big_js = "<script>window.X = { a: 1, b: 2, c: 3, d: 4 };</script>";
  const auto capped = cap_sb.scrape_from_string(big_js);
  CHECK_FALSE(capped.contains("x"));
}
