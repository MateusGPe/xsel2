import json
from pathlib import Path
import pytest
import scraperpy

SAMPLE_HTML = """
<html>
  <body>
    <h1 class="product-title">  Super   Widget  </h1>
    <div class="price" data-currency="USD">$49.95</div>
    <span class="badge">New</span>
    <span class="badge">Sale</span>
    <ul class="specs"><li>Fast</li><li>Light</li></ul>
    <a class="docs-link" href="/manual.pdf">Docs</a>
    <script>window.__PRODUCT_STATE__ = {"sku": "W-100", "rating": 4.8};</script>
  </body>
</html>
"""

REPO_ROOT = Path(__file__).resolve().parents[2]


def test_from_json_dict_and_string():
    spec = {
        "version": 1,
        "fields": {
            "title": "h1.product-title",
            "currency": {"sel": ".price", "attr": "data-currency"},
            "price": {
                "select": ".price",
                "steps": [
                    "text",
                    {"regex_extract": {"pattern": r"([0-9]+\.[0-9]+)", "group_index": 1}},
                ],
            },
        },
    }
    s_dict = scraperpy.ScraperPy.from_json(spec)
    s_str = scraperpy.ScraperPy.from_json(json.dumps(spec))
    assert s_dict.from_string(SAMPLE_HTML) == {
        "title": "Super Widget",
        "currency": "USD",
        "price": "49.95",
    }
    assert s_str.from_string(SAMPLE_HTML) == s_dict.from_string(SAMPLE_HTML)
    assert s_dict.to_dict()["version"] == 1
    assert json.loads(s_dict.to_json()) == s_dict.to_dict()


def test_dsl_json_yaml_examples_match():
    dsl_scrapers = scraperpy.load_scrapers(str(REPO_ROOT / "examples" / "product.dsl"))
    json_scrapers = scraperpy.load_scrapers(str(REPO_ROOT / "examples" / "product.json"))
    sample = (REPO_ROOT / "examples" / "sample.html").read_text(encoding="utf-8")

    for name in ("product", "summary"):
        assert json_scrapers[name].from_string(sample) == dsl_scrapers[name].from_string(sample)

    if scraperpy.HAS_YAML:
        yaml_scrapers = scraperpy.load_scrapers(str(REPO_ROOT / "examples" / "product.yaml"))
        for name in ("product", "summary"):
            assert yaml_scrapers[name].from_string(sample) == dsl_scrapers[name].from_string(sample)


@pytest.mark.skipif(not scraperpy.HAS_YAML, reason="Built without XSEL_USE_YAML")
def test_yaml_round_trip_from_dsl():
    dsl = """
    item = Scraper()
      .select("h1.product-title").text().squish().set("title")
      .select(".badge").text().trim().set("badges")
    """
    scrapers = scraperpy.parse_dsl_string(dsl)
    yaml_text = scrapers["item"].to_yaml()
    reloaded = scraperpy.ScraperPy.from_yaml(yaml_text)
    assert reloaded.from_string(SAMPLE_HTML) == scrapers["item"].from_string(SAMPLE_HTML)
