#include <catch2/catch_test_macros.hpp>
#include "scraper/dsl_parser.hpp"
#include "scraper/spec/spec_loader.hpp"
#include "scraper/spec/yaml_codec.hpp"
#include <string>

namespace {

constexpr const char *kSampleHtml = R"html(
<html>
  <body>
    <h1 class="product-title">  Super   Widget  </h1>
    <div class="price" data-currency="USD">$49.95</div>
    <span class="badge">New</span>
    <span class="badge">Sale</span>
    <article class="card">
      <h2 class="name">Alpha</h2>
      <span class="tag">featured</span>
    </article>
    <article class="card">
      <h2 class="name">Beta</h2>
    </article>
    <script>window.__PRODUCT_STATE__ = {"sku": "W-100", "rating": 4.8};</script>
  </body>
</html>
)html";

} // namespace

TEST_CASE("JSON spec parses single scraper with fields shorthand and steps",
          "[spec][json]") {
  const std::string spec_json = R"json({
    "version": 1,
    "fields": {
      "title": "h1.product-title",
      "currency": { "sel": ".price", "attr": "data-currency" },
      "price": {
        "select": ".price",
        "steps": [
          "text",
          { "regex_extract": { "pattern": "([0-9]+\\.[0-9]+)", "group_index": 1 } }
        ]
      }
    }
  })json";

  auto scraper = scraper::spec::parse_scraper_json(spec_json);
  const auto out = scraper.scrape_from_string(kSampleHtml);
  REQUIRE(out.at("title").as<std::string>() == "Super Widget");
  REQUIRE(out.at("currency").as<std::string>() == "USD");
  REQUIRE(out.at("price").as<std::string>() == "49.95");
}

TEST_CASE("JSON spec supports bundle vars, $var, and finalize",
          "[spec][json]") {
  const std::string spec_json = R"json({
    "version": 1,
    "vars": {
      "title_sel": "h1.product-title",
      "keep": ["title", "sku"]
    },
    "scrapers": {
      "summary": {
        "extractors": [
          { "select": "${title_sel}", "steps": ["text", "squish", { "set": "title" }] },
          {
            "select": "script",
            "steps": [
              "text",
              { "js_block": "window.__PRODUCT_STATE__ =" },
              { "parse_js": ["state", true] }
            ]
          }
        ],
        "finalize": [
          { "jmespath": "{title: title, sku: state.sku, extra: state.rating}" },
          { "pick_keys": { "$var": "keep" } }
        ]
      }
    }
  })json";

  auto scrapers = scraper::spec::parse_scrapers_json(spec_json);
  REQUIRE(scrapers.contains("summary"));
  const auto out = scrapers.at("summary").scrape_from_string(kSampleHtml);
  REQUIRE(out.at("title").as<std::string>() == "Super Widget");
  REQUIRE(out.at("sku").as<std::string>() == "W-100");
  REQUIRE_FALSE(out.contains("extra"));
}

TEST_CASE("YAML spec supports control flow blocks and round-trip equivalence",
          "[spec][yaml]") {
  if (!scraper::spec::has_yaml_support()) {
    SKIP("Built with XSEL_USE_YAML=OFF");
  }

  const std::string dsl = R"dsl(
    cards = Scraper()
      .select("article.card", "items") {
        find("h2.name", Text) -> "name"
        | when_exists("span.tag") {
          find("span.tag", Text) -> "tag"
        }
      }
      .finalize {
        jmespath("{count: length(items), names: items[].name}")
      }
  )dsl";

  scraper::dsl::DslParser parser;
  auto from_dsl = parser.parse(dsl);
  const auto expected = from_dsl.at("cards").scrape_from_string(kSampleHtml);

  const std::string dumped_json =
      scraper::spec::dump_scrapers_json(from_dsl, true);
  auto from_json = scraper::spec::parse_scrapers_json(dumped_json);
  const auto json_out = from_json.at("cards").scrape_from_string(kSampleHtml);
  REQUIRE(json_out == expected);

  const std::string dumped_yaml = scraper::spec::dump_scrapers_yaml(from_dsl);
  auto from_yaml = scraper::spec::parse_scrapers_yaml(dumped_yaml);
  const auto yaml_out = from_yaml.at("cards").scrape_from_string(kSampleHtml);
  REQUIRE(yaml_out == expected);
}

TEST_CASE("Spec loader reports invalid step and invalid YAML clearly",
          "[spec][errors]") {
  REQUIRE_THROWS(scraper::spec::parse_scraper_json(R"({
    "extractors": [{ "select": "h1", "steps": ["does_not_exist"] }]
  })"));

  if (scraper::spec::has_yaml_support()) {
    REQUIRE_THROWS(scraper::spec::parse_scraper_yaml("a: [1, 2\nb: 3"));
  }
}
