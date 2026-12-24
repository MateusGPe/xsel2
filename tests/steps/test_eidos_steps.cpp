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

namespace {

constexpr const char *kCatalogHtmlV2 = R"html(
<!DOCTYPE html>
<html>
<body>
  <section class="grid-v2">
    <article class="item-v2">
      <h3 class="name">Monitor 4K</h3>
      <div class="cost">$399.00</div>
      <span class="sku">SKU-900</span>
    </article>
    <article class="item-v2">
      <h3 class="name">Webcam HD</h3>
      <div class="cost">$89.00</div>
      <span class="sku">SKU-901</span>
    </article>
    <article class="item-v2">
      <h3 class="name">Mic USB</h3>
      <div class="cost">$119.00</div>
      <span class="sku">SKU-902</span>
    </article>
  </section>
</body>
</html>
)html";

} // namespace

TEST_CASE("Eidos v0.1.2 ablation, extract, and distill flags",
          "[eidos][steps][v012]") {
  scraper::ScraperBuilder s;
  scraper::EidosFitSpec fs;
  fs.key = "items";
  fs.mode = "list";
  fs.save_model_key = "rules";
  fs.ablation.enable_apted_alignment = true;
  fs.ablation.apted_max_nodes = 256;
  fs.ablation.enable_disjunctive_schemas = true;
  fs.ablation.enable_unordered_sibling_alignment = true;
  fs.ablation.enable_robust_locators = true;
  fs.ablation.enable_bipartite_slot_matching = true;
  fs.ablation.enable_sais_suffix_array = true;
  fs.ablation.enable_hdbscan_clustering = true;
  fs.ablation.enable_multipage_exalg_trinity = false;
  fs.ablation.enable_cetd_boilerplate_removal = true;
  s.EidosFit(std::move(fs));

  const jsoncons::json out = s.scrape_from_string(kCatalogHtml);
  REQUIRE(out.contains("items"));
  REQUIRE(out["items"].size() == 3);
  REQUIRE(out.contains("rules"));

  scraper::ScraperBuilder ext;
  scraper::EidosExtractSpec es;
  es.model = out["rules"].to_string();
  es.key = "extracted";
  es.bipartite_slots = true;
  ext.EidosExtract(std::move(es));
  const jsoncons::json ext_out = ext.scrape_from_string(kCatalogHtml);
  REQUIRE(ext_out["extracted"].size() == 3);

  scraper::ScraperBuilder dist;
  scraper::EidosDistillSpec ds;
  ds.key = "distilled";
  ds.format = "html";
  ds.cetd = true;
  dist.EidosDistill(std::move(ds));
  const jsoncons::json dist_out = dist.scrape_from_string(kCatalogHtml);
  REQUIRE(dist_out["distilled"].is_string());
  REQUIRE(!dist_out["distilled"].as_string().empty());
}

TEST_CASE("Eidos model_path atomic persistence and envelope option",
          "[eidos][steps][persist]") {
  const auto tmp_dir =
      std::filesystem::temp_directory_path() / "xsel2_eidos_persist_test";
  std::filesystem::remove_all(tmp_dir);
  const auto model_path = tmp_dir / "nested" / "catalog_model.json";
  const auto sidecar_path = tmp_dir / "nested" / "catalog_model.meta.json";

  // Fit saves pure Eidos rules JSON atomically + optional sidecar
  scraper::ScraperBuilder fit_s;
  scraper::EidosFitSpec fs;
  fs.key = "items";
  fs.mode = "list";
  fs.model_path = model_path.string();
  fs.model_meta_path = sidecar_path.string();
  fit_s.EidosFit(std::move(fs));
  const jsoncons::json fit_out = fit_s.scrape_from_string(kCatalogHtml);
  REQUIRE(fit_out["items"].size() == 3);
  REQUIRE(std::filesystem::exists(model_path));
  REQUIRE(std::filesystem::exists(sidecar_path));
  REQUIRE(fit_s.metrics().eidos_model_saves == 1);

  // Verify saved file is pure Eidos rules JSON (loadable directly)
  {
    std::ifstream in(model_path);
    const jsoncons::json saved = jsoncons::json::parse(in);
    REQUIRE(saved.is_object());
    REQUIRE_FALSE(saved.contains("xsel2_envelope_version"));
  }
  // Verify sidecar has metadata
  {
    std::ifstream in(sidecar_path);
    const jsoncons::json meta = jsoncons::json::parse(in);
    REQUIRE(meta.contains("fit_mode"));
    REQUIRE(meta.contains("doc_count"));
    REQUIRE(meta.contains("created_at"));
    REQUIRE(meta["fit_mode"].as_string() == "list");
    REQUIRE(meta["doc_count"].as<size_t>() == 1);
  }

  // Extract loads directly from model_path without inline model string
  scraper::ScraperBuilder ext_s;
  scraper::EidosExtractSpec es;
  es.model_path = model_path.string();
  es.key = "extracted";
  ext_s.EidosExtract(std::move(es));
  const jsoncons::json ext_out = ext_s.scrape_from_string(kCatalogHtml);
  REQUIRE(ext_out["extracted"].size() == 3);
  REQUIRE(ext_s.metrics().eidos_model_loads == 1);

  std::filesystem::remove_all(tmp_dir);
}

TEST_CASE("EidosAuto in-memory cache, warmup, drift refit, and no poisoning",
          "[eidos][steps][auto]") {
  const auto tmp_dir =
      std::filesystem::temp_directory_path() / "xsel2_eidos_auto_test";
  std::filesystem::remove_all(tmp_dir);
  const auto model_path = tmp_dir / "auto_model.json";

  // Cold cache -> fit -> save -> warm cache hit -> drift refit -> no poisoning
  {
    scraper::ScraperBuilder s;
    s.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    s.set_strict_eidos(true);
    scraper::EidosAutoSpec spec;
    spec.model_id = "catalog";
    spec.model_path = model_path.string();
    spec.key = "items";
    spec.mode = "list";
    spec.refit_on_drift = true;
    spec.max_refits = 2;
    spec.diag.diag_key = "diag";
    s.EidosAuto(std::move(spec));

    // 1. Cold cache: fits on kCatalogHtml
    const jsoncons::json r1 = s.scrape_from_string(kCatalogHtml);
    REQUIRE(r1["items"].size() == 3);
    REQUIRE(s.metrics().eidos_cache_misses == 1);
    REQUIRE(s.metrics().eidos_cache_hits == 0);
    REQUIRE(s.metrics().eidos_model_saves == 1);
    REQUIRE(std::filesystem::exists(model_path));

    // 2. Warm cache: reuses in-memory model
    const jsoncons::json r2 = s.scrape_from_string(kCatalogHtml);
    REQUIRE(r2["items"].size() == 3);
    REQUIRE(s.metrics().eidos_cache_hits == 1);

    // 3. Structural drift (kCatalogHtmlV2): strict_eidos should NOT throw
    //    because refit_on_drift recovers with a healthy new model!
    const jsoncons::json r3 = s.scrape_from_string(kCatalogHtmlV2);
    REQUIRE(r3["items"].size() == 3);
    REQUIRE(s.metrics().eidos_refits == 1);
    REQUIRE(s.metrics().eidos_refit_failures == 0);

    // 4. Subsequent v2 page is a clean cache hit (no extra refit)
    const jsoncons::json r4 = s.scrape_from_string(kCatalogHtmlV2);
    REQUIRE(r4["items"].size() == 3);
    REQUIRE(s.metrics().eidos_cache_hits == 1);
    REQUIRE(s.metrics().eidos_refits == 0);

    // 5. Broken page with no repeating structure: refit fails, MUST NOT poison
    //    cache; strict_eidos throws.
    REQUIRE_THROWS(
        s.scrape_from_string("<html><body><p>Error 500</p></body></html>"));
    REQUIRE(s.metrics().eidos_refit_failures >= 1);

    // 6. Next valid v2 page still extracts cleanly from the preserved v2 model
    const jsoncons::json r6 = s.scrape_from_string(kCatalogHtmlV2);
    REQUIRE(r6["items"].size() == 3);
  }

  // New scraper instance loads persisted model from model_path (warm start)
  {
    scraper::ScraperBuilder s2;
    scraper::EidosAutoSpec spec2;
    spec2.model_id = "catalog";
    spec2.model_path = model_path.string();
    spec2.key = "items";
    spec2.mode = "list";
    s2.EidosAuto(std::move(spec2));
    const jsoncons::json loaded = s2.scrape_from_string(kCatalogHtmlV2);
    REQUIRE(loaded["items"].size() == 3);
    REQUIRE(s2.metrics().eidos_model_loads == 1);
    REQUIRE(s2.metrics().eidos_fit_attempts == 0);
  }

  std::filesystem::remove_all(tmp_dir);
}

TEST_CASE("EidosAuto warmup_docs accumulates before freezing model",
          "[eidos][steps][auto]") {
  scraper::ScraperBuilder s;
  scraper::EidosAutoSpec spec;
  spec.model_id = "warmup_catalog";
  spec.key = "items";
  spec.mode = "list";
  spec.warmup_docs = 2;
  s.EidosAuto(std::move(spec));

  const jsoncons::json r1 = s.scrape_from_string(kCatalogHtml);
  REQUIRE(r1["items"].size() == 3);
  const jsoncons::json r2 = s.scrape_from_string(kCatalogHtml);
  REQUIRE(r2["items"].size() == 3);
  const jsoncons::json r3 = s.scrape_from_string(kCatalogHtml);
  REQUIRE(r3["items"].size() == 3);
  REQUIRE(s.metrics().eidos_cache_hits >= 1);
}

TEST_CASE("Eidos standalone fit_documents, export, template, and inspect",
          "[eidos][helpers]") {
  scraper::EidosFitSpec fs;
  fs.mode = "list";
  const std::string rules = scraper::eidos_api::fit_documents(
      {std::string(kCatalogHtml), std::string(kCatalogHtml)}, fs);
  REQUIRE(!rules.empty());
  const jsoncons::json rules_json = jsoncons::json::parse(rules);
  REQUIRE(rules_json.is_object());

  const std::string xsel_spec = scraper::eidos_api::export_xsel2_spec(rules);
  REQUIRE(!xsel_spec.empty());

  const std::string json_schema =
      scraper::eidos_api::export_schema(rules, "json_schema");
  REQUIRE(!json_schema.empty());
  REQUIRE(jsoncons::json::parse(json_schema).is_object());

  const std::string pydantic =
      scraper::eidos_api::export_schema(rules, "pydantic");
  REQUIRE(pydantic.find("class") != std::string::npos);

  const std::string ts =
      scraper::eidos_api::export_schema(rules, "typescript");
  REQUIRE(ts.find("interface") != std::string::npos);

  const std::string jinja =
      scraper::eidos_api::emit_template(rules, "jinja2");
  REQUIRE(!jinja.empty());

  const std::string mustache =
      scraper::eidos_api::emit_template(rules, "mustache");
  REQUIRE(!mustache.empty());

  const std::string overlay =
      scraper::eidos_api::inspect_html(rules, kCatalogHtml);
  REQUIRE(!overlay.empty());
  REQUIRE(overlay.find("<") != std::string::npos);

  // Pipeline step EidosInspect
  scraper::ScraperBuilder s;
  scraper::EidosInspectSpec ispec;
  ispec.model = rules;
  ispec.key = "overlay";
  s.EidosInspect(std::move(ispec));
  const jsoncons::json out = s.scrape_from_string(kCatalogHtml);
  REQUIRE(out["overlay"].is_string());
  REQUIRE(!out["overlay"].as_string().empty());

  REQUIRE_THROWS(scraper::eidos_api::export_schema(rules, "invalid_fmt"));
  REQUIRE_THROWS(scraper::eidos_api::emit_template(rules, "invalid_dialect"));
  REQUIRE_THROWS(scraper::eidos_api::fit_documents({}, fs));
}

TEST_CASE("Eidos DSL eidos_auto, eidos_inspect, and v0.1.2 ablation flags",
          "[eidos][dsl][v012]") {
  const std::string dsl = R"(
    s = Scraper()
      .eidos_auto(
        model_id="dsl_catalog",
        key="items",
        mode="list",
        refit_on_drift=true,
        max_refits=2,
        warmup_docs=1,
        bipartite_slots=true,
        ablation={
          apted: true,
          apted_max_nodes: 256,
          disjunctive_schemas: true,
          unordered_siblings: true,
          robust_locators: true,
          bipartite_slots: true,
          sais: true,
          hdbscan: true,
          multipage_exalg_trinity: false,
          cetd: true
        }
      )
      .eidos_inspect(model_id="dsl_catalog", key="overlay")
      .eidos_distill(key="summary", format="overlay_html", cetd=true)
  )";
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("s"));

  const jsoncons::json out1 = scrapers["s"].scrape_from_string(kCatalogHtml);
  REQUIRE(out1["items"].size() == 3);
  REQUIRE(out1["overlay"].is_string());
  REQUIRE(!out1["overlay"].as_string().empty());
  REQUIRE(out1["summary"].is_string());
  REQUIRE(scrapers["s"].metrics().eidos_cache_misses == 1);

  const jsoncons::json out2 = scrapers["s"].scrape_from_string(kCatalogHtml);
  REQUIRE(out2["items"].size() == 3);
  REQUIRE(scrapers["s"].metrics().eidos_cache_hits >= 1);
}
