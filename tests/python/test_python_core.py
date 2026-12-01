from pathlib import Path
import subprocess
import sys
import pytest

import scraperpy as sp


SAMPLE_HTML = """
<html>
  <body>
    <h1 class="title">  Widget   Pro  </h1>
    <ul class="tags">
      <li>fast</li>
      <li>cheap</li>
      <li>fast</li>
    </ul>
    <script>
      window.__STATE__ = { name: "Widget", count: 3, active: true };
    </script>
  </body>
</html>
"""


def test_scraper_basic_extraction():
    scraper = (
        sp.ScraperPy()
        .select("h1.title")
        .text()
        .squish()
        .set("title")
        .select("ul.tags")
        .find_all("li", sp.Value.Text)
        .unique()
        .set("tags")
    )
    res = scraper.from_string(SAMPLE_HTML)
    assert res["title"] == "Widget Pro"
    assert res["tags"] == ["fast", "cheap"]


def test_scraper_block_parser_and_types():
    scraper = (
        sp.ScraperPy()
        .select("script")
        .text()
        .extract_js_blocks(["window.__STATE__"])
    )
    res = scraper.from_string(SAMPLE_HTML)
    state = res["window"]["__STATE__"]
    assert state == {"name": "Widget", "count": 3, "active": True}


def test_scraper_empty_html_and_default_on_whitespace():
    scraper = sp.ScraperPy().select("h1").text().default("N/A").set("title")
    assert scraper.from_string("") == {}
    assert scraper.from_string("<h1>   </h1>") == {"title": "N/A"}


def test_ahocorasick_full_api():
    ac = sp.AhoCorasick()
    assert ac.add_pattern("alpha") == 0
    assert ac.add_pattern("beta") == 1
    assert ac.pattern_count() == 2
    ac.build()

    assert ac.contains_any("xxalphayy")
    assert not ac.contains_any("gamma")
    assert ac.has_all("alpha and beta")
    assert not ac.has_all("alpha only")

    matches = ac.search("alpha beta alpha")
    assert [(m[0], m[1], m[2], m[3]) for m in matches] == [
        (0, 5, "alpha", 0),
        (6, 10, "beta", 1),
        (11, 16, "alpha", 0),
    ]

    with pytest.raises(RuntimeError):
        ac.add_pattern("gamma")

    ac.clear()
    assert ac.pattern_count() == 0
    assert ac.add_pattern("gamma") == 0
    ac.build()
    assert ac.contains_any("gamma")


def test_dsl_parse_and_load_file():
    dsl = """
    product = Scraper()
      .select("h1.title").text().squish() -> "title"
      .select("ul.tags").find_all("li", Text).unique() -> "tags";
    """
    scrapers = sp.parse_dsl_string(dsl)
    assert "product" in scrapers
    res = scrapers["product"].from_string(SAMPLE_HTML)
    assert res["title"] == "Widget Pro"
    assert res["tags"] == ["fast", "cheap"]

    repo_root = Path(__file__).resolve().parent.parent.parent
    loaded = sp.load_scrapers(filepath=str(repo_root / "examples" / "product.dsl"))
    assert "product" in loaded
    sample_res = loaded["product"].from_file(str(repo_root / "examples" / "sample.html"))
    assert sample_res[0]["title"] == "Mechanical Keyboard Pro"


def test_json_query_and_schema_helpers():
    doc = {"user": {"name": "Ada", "scores": [10, 20, 30]}}
    assert sp.jmespath_eval(doc, "user.scores[1]") == 20
    assert sp.jsonpath_query(doc, "$.user.scores[0:2]") == [10, 20]


def test_json_schema_validate():
    schema = {
        "type": "object",
        "required": ["name"],
        "properties": {"name": {"type": "string"}},
    }
    ok, errors = sp.json_schema_validate({"name": "Ada"}, schema)
    assert ok is True
    assert errors == []

    ok, errors = sp.json_schema_validate({"name": 123}, schema)
    assert ok is False
    assert len(errors) > 0


@pytest.mark.parametrize(
    "fn,args",
    [
        (sp.jmespath_eval, ({}, "invalid[[")),
        (sp.jsonpath_query, ({"a": 1}, "$[invalid")),
        (sp.parse_dsl_string, ("broken = (;",)),
    ],
)
def test_error_propagation(fn, args):
    with pytest.raises(RuntimeError):
        fn(*args)


def test_marketplace_example_synergy():
    repo_root = Path(__file__).resolve().parent.parent.parent
    html = (repo_root / "examples" / "marketplace_sample.html").read_text(encoding="utf-8")

    # Aho-Corasick pre-scan
    ac = sp.AhoCorasick()
    for pat in ["window.__CATALOG_STATE__", "window.__PROMO_CONFIG__", "application/ld+json", "text/csv"]:
        ac.add_pattern(pat)
    ac.build()
    assert ac.has_all(html)

    scrapers = sp.load_scrapers(str(repo_root / "examples" / "marketplace.dsl"))
    assert {"catalog_full", "catalog_summary", "product_skus"} <= set(scrapers.keys())

    full = scrapers["catalog_full"].from_string(html)
    assert full["storefront"]["promo"] == "Featured: Save 20% on Audio & Keyboards!"
    assert full["hydration"]["apiBase"] == "https://cdn.example.com/catalog/v2"
    assert full["hydration"]["fulfillment"] == {"tier": "prime", "warehouse": "US-EAST"}
    assert full["hydration"]["deprecatedFlag"] is None
    assert "apiSecret" not in full["hydration"]["internal"]
    assert "wholesaleCost" not in full["hydration"]["internal"]
    assert full["hydration"]["featuredSkus"] == ["APX-101", "APX-202"]
    assert full["window"]["__PROMO_CONFIG__"]["code"] == "SPRING20"
    assert full["json_ld"]["numberOfItems"] == 3
    assert len(full["shipping_rates"]) == 3
    assert "_schema_errors" not in full

    summary = scrapers["catalog_summary"].from_string(html)
    assert summary["warehouse"] == "US-EAST"
    assert [p["sku"] for p in summary["in_stock_products"]] == ["APX-101", "APX-202"]
    assert summary["shipping_carriers"] == ["ApexAir", "GroundX", "EuroPost"]

    assert scrapers["product_skus"].from_string(html) == ["APX-101", "APX-202", "APX-303"]

    assert sp.jsonpath_query(full, "$.products[?(@.category == 'audio')].name") == ["Studio Monitor Headphones"]
    assert sp.jmespath_eval(full, "window.__PROMO_CONFIG__.discountPct") == 20
