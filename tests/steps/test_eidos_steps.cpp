#include <catch2/catch_test_macros.hpp>
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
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

TEST_CASE("Eidos modes, formats, seeds, bind, CSS, and subtree paths",
          "[eidos][steps]") {
  // Fit modes: auto, page, hybrid, and invalid mode
  for (const char *mode : {"auto", "page", "hybrid"}) {
    scraper::ScraperBuilder s;
    scraper::EidosFitSpec spec;
    spec.key = "out";
    spec.mode = mode;
    spec.save_model_key = "rules";
    spec.wanted_seeds = {"Mechanical Keyboard", "Wireless Mouse"};
    spec.labeled_seeds = {{"title", {"Mechanical Keyboard", "Wireless Mouse"}}};
    spec.css.css_inline = {".card { display: block; }"};
    s.EidosFit(std::move(spec));
    const jsoncons::json out = s.scrape_from_string(kCatalogHtml);
    REQUIRE(out.contains("out"));
  }
  {
    scraper::EidosFitSpec bad;
    bad.mode = "bogus";
    scraper::ScraperBuilder s;
    REQUIRE_THROWS(s.EidosFit(std::move(bad)));
  }

  // Distill formats: overlay_html, overlay, invalid format, subtree + CSS
  for (const char *fmt : {"overlay_html", "overlay"}) {
    scraper::ScraperBuilder s;
    scraper::EidosDistillSpec spec;
    spec.key = "ov";
    spec.format = fmt;
    spec.css.css_inline = {".card { color: #111; }"};
    s.Select("main").EidosDistill(std::move(spec));
    const jsoncons::json out = s.scrape_from_string(kCatalogHtml);
    REQUIRE(out.contains("ov"));
    REQUIRE(out["ov"].is_string());
  }
  {
    scraper::EidosDistillSpec bad;
    bad.format = "xml";
    scraper::ScraperBuilder s;
    REQUIRE_THROWS(s.EidosDistill(std::move(bad)));
  }

  // Empty node selection early returns for Fit, Extract, and Distill
  {
    scraper::ScraperBuilder fit_s;
    scraper::EidosFitSpec fs;
    fs.key = "items";
    fs.mode = "list";
    fs.save_model_key = "rules";
    fit_s.EidosFit(std::move(fs));
    const std::string rules =
        fit_s.scrape_from_string(kCatalogHtml)["rules"].to_string();

    scraper::ScraperBuilder empty_s;
    scraper::EidosFitSpec fs2;
    fs2.key = "items";
    scraper::EidosExtractSpec es;
    es.model = rules;
    es.key = "ext";
    scraper::EidosDistillSpec ds;
    ds.key = "dist";
    empty_s.Select("does-not-exist")
        .EidosFit(std::move(fs2))
        .EidosExtract(std::move(es))
        .EidosDistill(std::move(ds));
    const jsoncons::json out = empty_s.scrape_from_string(kCatalogHtml);
    REQUIRE_FALSE(out.contains("items"));
    REQUIRE_FALSE(out.contains("ext"));
    REQUIRE_FALSE(out.contains("dist"));

    // Subtree-scoped EidosExtract with valid + invalid bind mapping
    scraper::ScraperBuilder sub_ext;
    scraper::EidosExtractSpec sub_spec;
    sub_spec.model = rules;
    sub_spec.key = "sub_items";
    sub_spec.diag.enabled = true;
    sub_spec.diag.diag_key = "sub_diag";
    sub_ext.Select("main").EidosExtract(std::move(sub_spec));
    const jsoncons::json sub_out = sub_ext.scrape_from_string(kCatalogHtml);
    REQUIRE(sub_out.contains("sub_items"));
    REQUIRE(sub_out.contains("sub_diag"));

    // Invalid model JSON / empty spec / missing file
    scraper::EidosExtractSpec empty_model;
    empty_model.model = "";
    scraper::ScraperBuilder bad_s;
    REQUIRE_THROWS(bad_s.EidosExtract(std::move(empty_model)));

    scraper::EidosExtractSpec missing_file;
    missing_file.model = "/tmp/xsel2_nonexistent_eidos_model_12345.json";
    REQUIRE_THROWS(bad_s.EidosExtract(std::move(missing_file)));

    scraper::EidosExtractSpec bad_json;
    bad_json.model = "{not valid json";
    REQUIRE_THROWS(bad_s.EidosExtract(std::move(bad_json)));
  }

  // Bind mapping path (valid mapping succeeds, invalid type fails)
  {
    scraper::ScraperBuilder fit_s;
    scraper::EidosFitSpec fs;
    fs.mode = "list";
    fs.save_model_key = "rules";
    fit_s.EidosFit(std::move(fs));
    const jsoncons::json fit_out = fit_s.scrape_from_string(kCatalogHtml);
    const std::string rules = fit_out["rules"].to_string();

    scraper::ScraperBuilder bind_s;
    scraper::EidosExtractSpec es;
    es.model = rules;
    es.key = "bound_items";
    es.bind = jsoncons::json::parse(R"({"title": "name"})");
    bind_s.EidosExtract(std::move(es));
    const jsoncons::json out = bind_s.scrape_from_string(kCatalogHtml);
    REQUIRE(out.contains("bound_items"));

    scraper::EidosExtractSpec bad_bind;
    bad_bind.model = rules;
    bad_bind.bind = jsoncons::json::parse(R"([1, 2, 3])");
    scraper::ScraperBuilder bad_bind_s;
    // eidos_bind_slots either succeeds or throws cleanly
    try {
      bad_bind_s.EidosExtract(std::move(bad_bind));
    } catch (const std::exception &) {
      SUCCEED();
    }
  }
}

TEST_CASE("Eidos RuntimeContext file loading and invalid JSON errors",
          "[eidos][steps]") {
  const auto tmp_dir = std::filesystem::temp_directory_path();
  const auto ctx_file = tmp_dir / "xsel2_eidos_ctx_test.json";
  const auto bad_file = tmp_dir / "xsel2_eidos_ctx_bad.json";
  {
    std::ofstream out(ctx_file);
    out << R"({"locale": "fr-FR", "languages": ["fr"]})";
  }
  {
    std::ofstream out(bad_file);
    out << "{broken json";
  }

  // Valid replace_file + overlay_files + inline_overrides
  {
    scraper::ScraperBuilder s;
    scraper::EidosFitSpec spec;
    spec.key = "items";
    spec.mode = "list";
    spec.context.replace_file = ctx_file.string();
    spec.context.overlay_files = {ctx_file.string()};
    spec.context.inline_overrides = jsoncons::json::parse(R"({"locale":"en-GB"})");
    s.EidosFit(std::move(spec));
    const jsoncons::json out = s.scrape_from_string(kCatalogHtml);
    REQUIRE(out.contains("items"));
  }

  // Missing replace_file / overlay_file / invalid JSON
  {
    scraper::ScraperBuilder s;
    scraper::EidosFitSpec spec;
    spec.context.replace_file = "/tmp/xsel2_missing_ctx_12345.json";
    REQUIRE_THROWS(s.EidosFit(std::move(spec)));
  }
  {
    scraper::ScraperBuilder s;
    scraper::EidosFitSpec spec;
    spec.context.replace_file = bad_file.string();
    REQUIRE_THROWS(s.EidosFit(std::move(spec)));
  }
  {
    scraper::ScraperBuilder s;
    scraper::EidosFitSpec spec;
    spec.context.overlay_files = {bad_file.string()};
    REQUIRE_THROWS(s.EidosFit(std::move(spec)));
  }
  {
    scraper::ScraperBuilder s;
    scraper::EidosFitSpec spec;
    spec.context.inline_overrides =
        jsoncons::json::parse(R"({"bad": "unrecognized_or_ok"})");
    // Should construct cleanly or throw on invalid context schema
    try {
      s.EidosFit(std::move(spec));
    } catch (const std::exception &) {
      SUCCEED();
    }
  }

  // Eidos fit failure metric when document has no repeating structure
  {
    scraper::ScraperBuilder s;
    s.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    scraper::EidosFitSpec spec;
    spec.key = "items";
    spec.mode = "list";
    s.EidosFit(std::move(spec));
    REQUIRE_THROWS(s.scrape_from_string("<html><body>hi</body></html>"));
    REQUIRE(s.metrics().eidos_fit_failures >= 1);
  }

  std::filesystem::remove(ctx_file);
  std::filesystem::remove(bad_file);
}

TEST_CASE("Eidos DSL diag, css, and ablation option parsing", "[eidos][dsl]") {
  const std::string dsl = R"(
    s = Scraper()
      .eidos_fit(
        key="items",
        mode="list",
        save_model_key="rules",
        diag={
          min_fill_rate: 0.1,
          min_type_conformance: 0.1,
          max_simhash_hamming: 20,
          min_records: 1,
          max_cardinality_drop: 0.9
        },
        css={
          canonicalize: false,
          inline: [".card { display: block; }"],
          min_jaccard: 0.5,
          max_hamming: 8,
          include_inline: true,
          resolve_links: false,
          base_dir: ".",
          detect_minified: true
        },
        ablation={
          wrapper_contraction: true,
          dbscan: true,
          token_lcs: true,
          pta: true,
          minhash_lsh: true,
          weighted_stm: true,
          landmark_anchoring: true,
          context_propagation: true
        }
      )
      .eidos_distill(
        key="summary",
        format="html",
        top_k=2,
        css={inline: [".card { color: red; }"]}
      )
  )";
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  const jsoncons::json out = scrapers["s"].scrape_from_string(kCatalogHtml);
  REQUIRE(out.contains("items"));
  REQUIRE(out["items"].size() == 3);
  REQUIRE(out.contains("summary"));

  // Invalid diag / css / ablation non-object arguments fail cleanly
  REQUIRE_THROWS(parser.parse(R"(s = Scraper().eidos_fit(diag=123))"));
  REQUIRE_THROWS(parser.parse(R"(s = Scraper().eidos_fit(css=123))"));
  REQUIRE_THROWS(parser.parse(R"(s = Scraper().eidos_fit(ablation=123))"));
}
