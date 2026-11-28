#include "scraper/dsl_parser.hpp"
#include "cli/cli_common.hpp"
#include <catch2/matchers/catch_matchers_all.hpp>
#include "scraper/scraper.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <sstream>

TEST_CASE("Scraper extracts typed JSON, counts, and JMESPath transforms",
          "[scraper]") {
  const std::string html = R"(
    <html>
      <body>
        <h1>  Catalog  </h1>
        <div class="item">
          <span class="name">Lamp</span>
          <span class="tag">home</span>
          <span class="tag">sale</span>
        </div>
        <div class="item">
          <span class="name">Chair</span>
          <span class="tag">office</span>
        </div>
        <script type="application/json">
          {
            active: true,
            discount: 0.15,
            limit: 100
          }
        </script>
      </body>
    </html>
  )";

  scraper::ScraperBuilder builder;
  builder.Select("h1", "")
      .Text()
      .Squish()
      .Set("title")
      .Select("div.item", "items")
      .Find(".name", scraper::QueryAllStep::Type::Text)
      .Set("name")
      .FindAll(".tag", scraper::QueryAllStep::Type::Text)
      .Tee({std::make_shared<scraper::CountValuesStep>("tag_count")})
      .Set("tags")
      .Select("script[type='application/json']", "config")
      .Text()
      .ParseJs("", true);

  const auto res = builder.scrape_from_string(html);
  REQUIRE(res.is_object());
  CHECK(res["title"].as<std::string>() == "Catalog");

  REQUIRE(res["items"].is_array());
  REQUIRE(res["items"].size() == 2);
  CHECK(res["items"][0]["name"].as<std::string>() == "Lamp");
  CHECK(res["items"][0]["tag_count"].is_int64());
  CHECK(res["items"][0]["tag_count"].as<int64_t>() == 2);
  CHECK(res["items"][1]["tag_count"].as<int64_t>() == 1);

  REQUIRE(res["config"].is_object());
  CHECK(res["config"]["active"].as<bool>() == true);
  CHECK(res["config"]["discount"].as<double>() == Catch::Approx(0.15));
  CHECK(res["config"]["limit"].as<int64_t>() == 100);
}

TEST_CASE("DslParser supports jmespath and jsonpath pipelines", "[scraper][dsl]") {
  const std::string dsl = R"(
    catalog = Scraper()
      .select("div.item", "items")
      .find(".name", Value.Text).set("name")
      .find(".price", Value.Text).set("price")
      .jmespath("items[].name");
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("catalog"));

  const std::string html = R"(
    <div class="item"><span class="name">Pen</span><span class="price">2</span></div>
    <div class="item"><span class="name">Book</span><span class="price">12</span></div>
  )";

  const auto res = scrapers["catalog"].scrape_from_string(html);
  REQUIRE(res.is_array());
  REQUIRE(res.size() == 2);
  CHECK(res[0].as<std::string>() == "Pen");
  CHECK(res[1].as<std::string>() == "Book");
}

TEST_CASE("Scraper supports ErrorPolicy modes and multiple postponed steps",
          "[scraper][error_policy]") {
  const std::string html = R"(<div><span class="x">hello</span></div>)";

  // 1. CollectErrors captures step errors without throwing or writing to cerr
  scraper::ScraperBuilder collect_sb;
  collect_sb.set_error_policy(scraper::ErrorPolicy::CollectErrors);
  collect_sb.Select("div")
      .Find(".missing", scraper::QueryAllStep::Type::Text, {}, true, true)
      .Set("val");
  const auto collected_out = collect_sb.scrape_from_string(html);
  CHECK(collected_out.empty());
  CHECK(collect_sb.errors().size() == 1);

  // 2. ThrowOnError propagates step exceptions
  scraper::ScraperBuilder throw_sb;
  throw_sb.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  throw_sb.Select("div")
      .Find(".missing", scraper::QueryAllStep::Type::Text, {}, true, true)
      .Set("val");
  CHECK_THROWS_AS((void)throw_sb.scrape_from_string(html), std::runtime_error);

  // 3. Top-level dict steps run in order at the end
  scraper::ScraperBuilder multi_post;
  multi_post.Select("div")
      .Find(".x", scraper::QueryAllStep::Type::Text)
      .Set("val")
      .OmitKeys({"other"})
      .RenameKeys({{"val", "renamed"}});
  const auto post_out = multi_post.scrape_from_string(html);
  REQUIRE(post_out.contains("renamed"));
  CHECK(post_out["renamed"].as<std::string>() == "hello");
}

TEST_CASE("Scraper handles LogAndContinue, top-level step errors, empty and malformed HTML",
          "[scraper][edge]") {
  const std::string html = R"(<div><span class="x">hello</span></div>)";

  // LogAndContinue writes formatted error to custom stream
  scraper::ScraperBuilder log_sb;
  log_sb.set_error_policy(scraper::ErrorPolicy::LogAndContinue);
  log_sb.Select("div")
      .Find(".missing", scraper::QueryAllStep::Type::Text, {}, true, true)
      .Set("val");
  Document doc;
  doc.parseMemory(html);
  jsoncons::json out = jsoncons::json::object();
  std::ostringstream err_stream;
  log_sb.scrape_document(doc, out, "test_ctx", err_stream);
  CHECK(err_stream.str().find("[test_ctx]") != std::string::npos);
  CHECK(err_stream.str().find("Extractor error") != std::string::npos);

  // Postponed step failure under CollectErrors vs ThrowOnError
  scraper::ScraperBuilder post_err;
  post_err.set_error_policy(scraper::ErrorPolicy::CollectErrors);
  post_err.Select("div")
      .Find(".x", scraper::QueryAllStep::Type::Text)
      .Set("val")
      .JmesPath("invalid[[[");
  (void)post_err.scrape_from_string(html);
  CHECK(post_err.errors().size() == 1);

  post_err.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  CHECK_THROWS_AS((void)post_err.scrape_from_string(html), std::runtime_error);

  // Empty HTML and malformed unclosed tags
  scraper::ScraperBuilder basic;
  basic.Select("p").Text().Squish().Set("p");
  CHECK(basic.scrape_from_string("").empty());
  const auto malformed = basic.scrape_from_string("<div><p>unclosed <b>bold");
  REQUIRE(malformed.contains("p"));
  CHECK(malformed["p"].as<std::string>() == "unclosed bold");
}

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
  // A DslParser accumulates scrapers across calls, so use a dedicated one.
  scraper::dsl::DslParser fresh;
  auto one = fresh.parse(R"(only := Scraper().select("h1").text().set("h");)");
  REQUIRE(one.size() == 1);
  CHECK(run_dsl_scrapers(one, "", html) == jsoncons::json::parse(R"({"h":"Title"})"));
  CHECK(run_dsl_scrapers(one, "", "") == jsoncons::json::object());
  CHECK_NOTHROW((void)run_dsl_scrapers(one, "", "<h1>unclosed <b"));
}
