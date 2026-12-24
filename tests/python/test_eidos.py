import pytest
import scraperpy

CATALOG_HTML = """
<!DOCTYPE html>
<html>
<body>
  <main>
    <ul class="products">
      <li class="card"><h2 class="title">Alpha</h2><span class="price">$10.00</span></li>
      <li class="card"><h2 class="title">Beta</h2><span class="price">$20.00</span></li>
      <li class="card"><h2 class="title">Gamma</h2><span class="price">$30.00</span></li>
    </ul>
  </main>
</body>
</html>
"""


@pytest.mark.skipif(not scraperpy.HAS_EIDOS, reason="Built with XSEL_USE_EIDOS=OFF")
def test_eidos_fit_extract_distill_python():
    s = scraperpy.ScraperPy()
    s.eidos_fit(
        key="items",
        mode="list",
        normalize=True,
        context={"locale": "en-US"},
        save_model_key="rules",
        diag_key="diag",
        diag={"min_records": 1},
    )
    s.eidos_distill(key="distilled", format="html", top_k=2)

    out = s.from_string(CATALOG_HTML)
    assert len(out["items"]) == 3
    assert out["diag"]["healthy"] is True
    assert isinstance(out["rules"], dict)
    assert isinstance(out["distilled"], str) and len(out["distilled"]) > 0

    metrics = s.metrics()
    assert metrics["eidos_fit_attempts"] == 1
    assert metrics["eidos_distill_attempts"] == 1

    ext = scraperpy.ScraperPy()
    ext.eidos_extract(model=out["rules"], key="extracted")
    out2 = ext.from_string(CATALOG_HTML)
    assert len(out2["extracted"]) == 3
    assert ext.metrics()["eidos_extract_attempts"] == 1


CATALOG_HTML_V2 = """
<!DOCTYPE html>
<html>
<body>
  <section class="grid-v2">
    <article class="item-v2"><h3 class="name">One</h3><div class="cost">$11.00</div></article>
    <article class="item-v2"><h3 class="name">Two</h3><div class="cost">$22.00</div></article>
    <article class="item-v2"><h3 class="name">Three</h3><div class="cost">$33.00</div></article>
  </section>
</body>
</html>
"""


@pytest.mark.skipif(not scraperpy.HAS_EIDOS, reason="Built with XSEL_USE_EIDOS=OFF")
def test_eidos_auto_persist_and_helpers_python(tmp_path):
    model_path = str(tmp_path / "models" / "catalog.json")
    meta_path = str(tmp_path / "models" / "catalog.meta.json")

    s = scraperpy.ScraperPy()
    s.set_error_policy(scraperpy.ErrorPolicy.ThrowOnError)
    s.set_strict_eidos(True)
    s.eidos_auto(
        model_id="catalog",
        key="items",
        mode="list",
        model_path=model_path,
        model_meta_path=meta_path,
        refit_on_drift=True,
        max_refits=2,
        bipartite_slots=True,
        ablation={
            "apted": True,
            "apted_max_nodes": 256,
            "disjunctive_schemas": True,
            "unordered_siblings": True,
            "robust_locators": True,
            "bipartite_slots": True,
            "sais": True,
            "hdbscan": True,
            "cetd": True,
        },
    )
    s.eidos_inspect(model_id="catalog", key="overlay")
    s.eidos_distill(key="distilled", format="overlay_html", cetd=True)

    r1 = s.from_string(CATALOG_HTML)
    assert len(r1["items"]) == 3
    assert isinstance(r1["overlay"], str) and "<" in r1["overlay"]
    assert s.metrics()["eidos_cache_misses"] == 1
    assert s.metrics()["eidos_model_saves"] == 1

    r2 = s.from_string(CATALOG_HTML)
    assert len(r2["items"]) == 3
    assert s.metrics()["eidos_cache_hits"] >= 1

    # Structural drift triggers automatic refit under strict_eidos
    r3 = s.from_string(CATALOG_HTML_V2)
    assert len(r3["items"]) == 3
    assert s.metrics()["eidos_refits"] == 1

    # Extract directly from saved model_path
    ext = scraperpy.ScraperPy()
    ext.eidos_extract(model_path=model_path, key="items", bipartite_slots=True)
    r_ext = ext.from_string(CATALOG_HTML_V2)
    assert len(r_ext["items"]) == 3
    assert ext.metrics()["eidos_model_loads"] == 1

    # Standalone helpers
    rules_json = scraperpy.eidos_fit_documents(
        [CATALOG_HTML, CATALOG_HTML], mode="list"
    )
    assert isinstance(rules_json, str) and rules_json.startswith("{")
    assert len(scraperpy.eidos_export_xsel2_spec(rules_json)) > 0
    assert "properties" in scraperpy.eidos_export_schema(rules_json, "json_schema")
    assert "class" in scraperpy.eidos_export_schema(rules_json, "pydantic")
    assert "interface" in scraperpy.eidos_export_schema(rules_json, "typescript")
    assert len(scraperpy.eidos_emit_template(rules_json, "jinja2")) > 0
    assert len(scraperpy.eidos_emit_template(rules_json, "mustache")) > 0
    assert "<" in scraperpy.eidos_inspect(rules_json, CATALOG_HTML)
