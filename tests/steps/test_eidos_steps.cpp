#include <catch2/catch_test_macros.hpp>
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char *kCatalogHtml = R"html(
<!DOCTYPE html>
<html>
<body>
  <header><nav>Menu Home About</nav></header>
  <main>
    <ul class="products">
      <li class="card">
        <h2 class="title">Mechanical Keyboard</h2>
        <span class="price">$129.99</span>
        <a class="link" href="/p/kbd-1">Details</a>
      </li>
      <li class="card">
        <h2 class="title">Wireless Mouse</h2>
        <span class="price">$59.50</span>
        <a class="link" href="/p/mouse-2">Details</a>
      </li>
      <li class="card">
        <h2 class="title">USB-C Hub</h2>
        <span class="price">$34.00</span>
        <a class="link" href="/p/hub-3">Details</a>
      </li>
    </ul>
  </main>
</body>
</html>
)html";

} // namespace

TEST_CASE("EidosFit root zero-copy and save_model_key + EidosExtract",
          "[eidos][steps]") {
  scraper::ScraperBuilder fit_scraper;
  scraper::EidosFitSpec fit_spec;
  fit_spec.key = "items";
  fit_spec.mode = "list";
  fit_spec.normalize = true;
  fit_spec.base_url = "https://example.com";
  fit_spec.save_model_key = "model_rules";
  fit_spec.diag.enabled = true;
  fit_spec.diag.diag_key = "diag";
  fit_scraper.EidosFit(std::move(fit_spec));

  const jsoncons::json out = fit_scraper.scrape_from_string(kCatalogHtml);
  REQUIRE(out.contains("items"));
  REQUIRE(out["items"].is_array());
  REQUIRE(out["items"].size() == 3);
  REQUIRE(out.contains("diag"));
  REQUIRE(out["diag"]["healthy"].as<bool>());
  REQUIRE(out.contains("model_rules"));
  REQUIRE(out["model_rules"].is_object());
  REQUIRE(fit_scraper.metrics().eidos_fit_attempts == 1);
  REQUIRE(fit_scraper.metrics().eidos_fit_failures == 0);

  // Now reuse the saved rules_json in EidosExtract with bind & thread safety
  scraper::ScraperBuilder ext_scraper;
  scraper::EidosExtractSpec ext_spec;
  ext_spec.model = out["model_rules"].to_string();
  ext_spec.key = "extracted";
  ext_spec.diag.enabled = true;
  ext_spec.diag.diag_key = "diag";
  ext_scraper.EidosExtract(std::move(ext_spec));

  std::vector<std::thread> workers;
  std::vector<size_t> counts(4, 0);
  for (size_t i = 0; i < 4; ++i) {
    workers.emplace_back([&, i]() {
      scraper::ScraperBuilder local = ext_scraper;
      const jsoncons::json res = local.scrape_from_string(kCatalogHtml);
      counts[i] = res["extracted"].size();
    });
  }
  for (auto &t : workers) {
    t.join();
  }
  for (size_t c : counts) {
    REQUIRE(c == 3);
  }
}

TEST_CASE("EidosFit subtree-scoped and RuntimeContext overrides",
          "[eidos][steps]") {
  scraper::ScraperBuilder s;
  scraper::EidosFitSpec spec;
  spec.key = "products";
  spec.mode = "list";
  spec.context.inline_overrides = jsoncons::json::parse(R"({
    "locale": "pt-BR",
    "languages": ["pt", "en"]
  })");
  s.Select("main").EidosFit(std::move(spec));

  const jsoncons::json out = s.scrape_from_string(kCatalogHtml);
  REQUIRE(out.contains("products"));
  REQUIRE(out["products"].is_array());
  REQUIRE(out["products"].size() == 3);
}

TEST_CASE("EidosDistill html and json formats", "[eidos][steps]") {
  scraper::ScraperBuilder html_scraper;
  scraper::EidosDistillSpec html_spec;
  html_spec.key = "distilled";
  html_spec.format = "html";
  html_scraper.EidosDistill(std::move(html_spec));

  const jsoncons::json html_out = html_scraper.scrape_from_string(kCatalogHtml);
  REQUIRE(html_out.contains("distilled"));
  REQUIRE(html_out["distilled"].is_string());
  REQUIRE(!html_out["distilled"].as_string().empty());
  REQUIRE(html_scraper.metrics().eidos_distill_attempts == 1);

  scraper::ScraperBuilder json_scraper;
  scraper::EidosDistillSpec json_spec;
  json_spec.key = "distilled_json";
  json_spec.format = "json";
  json_scraper.EidosDistill(std::move(json_spec));

  const jsoncons::json json_out = json_scraper.scrape_from_string(kCatalogHtml);
  REQUIRE(json_out.contains("distilled_json"));
  REQUIRE((json_out["distilled_json"].is_object() ||
           json_out["distilled_json"].is_array()));
}

TEST_CASE("Eidos Exam Gate strict failure routes through ErrorPolicy",
          "[eidos][steps]") {
  scraper::ScraperBuilder fit_scraper;
  scraper::EidosFitSpec fit_spec;
  fit_spec.mode = "list";
  fit_spec.save_model_key = "rules";
  fit_scraper.EidosFit(std::move(fit_spec));
  const jsoncons::json fit_out = fit_scraper.scrape_from_string(kCatalogHtml);
  const std::string rules = fit_out["rules"].to_string();

  scraper::ScraperBuilder s;
  s.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  s.set_strict_eidos(true);
  scraper::EidosExtractSpec ext_spec;
  ext_spec.model = rules;
  ext_spec.key = "items";
  s.EidosExtract(std::move(ext_spec));

  REQUIRE_THROWS(
      s.scrape_from_string("<html><body><div>No match here</div></body></html>"));
  REQUIRE(s.metrics().eidos_gate_failures >= 1);
  REQUIRE(s.metrics().eidos_container_misses >= 1);
}

TEST_CASE("Eidos DSL eidos_fit and eidos_distill", "[eidos][dsl]") {
  const std::string dsl = R"(
    s = Scraper()
      .eidos_fit(key="items", mode="list", save_model_key="rules")
      .eidos_distill(key="summary", format="html", top_k=2)
  )";
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("s"));
  const jsoncons::json out = scrapers["s"].scrape_from_string(kCatalogHtml);
  REQUIRE(out.contains("items"));
  REQUIRE(out["items"].size() == 3);
  REQUIRE(out.contains("summary"));
  REQUIRE(out["summary"].is_string());
}
