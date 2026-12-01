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

    repo_root = Path(__file__).resolve().parent.parent
    loaded = sp.load_scrapers(filepath=str(repo_root / "examples" / "product.dsl"))
    assert "product" in loaded
    sample_res = loaded["product"].from_file(str(repo_root / "examples" / "sample.html"))
    assert sample_res[0]["title"] == "Mechanical Keyboard Pro"


def test_metadata_dsl_exhaustive():
    repo_root = Path(__file__).resolve().parent.parent
    scrapers = sp.load_scrapers(str(repo_root / "examples" / "metadata.dsl"))
    assert "metadata" in scrapers
    assert "metadata_summary" in scrapers

    html_path = str(repo_root / "examples" / "metadata_sample.html")
    meta = scrapers["metadata"].from_file(html_path)
    summary = scrapers["metadata_summary"].from_file(html_path)

    assert meta["basic"]["lang"] == "en-US"
    assert meta["basic"]["charset"] == "utf-8"
    assert meta["basic"]["title"] == "Definitive Guide to HTML Metadata & Schemas"
    assert meta["basic"]["fediverse_creator"] == "@ada@mastodon.social"
    assert meta["http_equiv"]["x_ua_compatible"] == "IE=edge"
    assert meta["open_graph"]["title"] == "Definitive Guide to HTML Metadata"
    assert meta["open_graph"]["locale_alternate"] == ["pt_BR", "es_ES"]
    assert meta["open_graph"]["article"]["tag"] == ["HTML", "OpenGraph"]
    assert meta["open_graph"]["product"]["price_amount"] == "49.90"
    assert meta["twitter"]["card"] == "summary_large_image"
    assert meta["twitter"]["label1"] == "Reading time"
    assert meta["twitter"]["app"]["iphone"]["id"] == "123456789"
    assert meta["facebook"]["app_id"] == "9876543210"
    assert meta["instagram_and_applinks"]["al_android"]["package"] == "com.techeditorial.reader"
    assert meta["dublin_core"]["dc_creator"] == "Ada Lovelace"
    assert meta["academic_and_publishing"]["citation_author"] == ["Lovelace, Ada", "Turing, Alan"]
    assert meta["apple"]["mobile_web_app_capable"] == "yes"
    assert meta["microsoft"]["tile_color"] == "#0f172a"
    assert meta["pinterest"]["rich_pin"] == "true"
    assert meta["verification"]["google"] == "google-verify-abc"
    assert meta["links"]["canonical"] == "https://example.com/articles/html-metadata"
    assert meta["links"]["webmention"] == "https://example.com/webmention"
    assert meta["json_ld"]["@type"] == "Article"
    assert meta["embedded_json"]["next_data"]["props"]["pageProps"]["articleId"] == 42
    assert meta["embedded_json"]["initial_state"]["user"]["role"] == "editor"
    assert meta["embedded_json"]["importmap"]["imports"]["lodash"] == "https://esm.sh/lodash@4.17.21"
    assert meta["microdata"]["scopes"]["itemtype"] == "https://schema.org/TechArticle"
    assert any(p["itemprop"] == "datePublished" and p["datetime"] == "2026-11-19" for p in meta["microdata"]["props"])
    assert meta["definition_lists"]["lists"]["id"] == "article-meta"
    assert meta["definition_lists"]["terms"][0]["text"] == "Language"
    assert meta["definition_lists"]["descriptions"][0]["itemprop"] == "inLanguage"
    assert meta["definition_lists"]["descriptions"][0]["text"] == "en-US"
    assert meta["rdfa"]["types"]["typeof"] == "Organization"
    assert len(meta["all_meta"]) >= 40
    assert len(meta["all_links"]) >= 10

    assert summary["title"] == "Definitive Guide to HTML Metadata"
    assert summary["url"] == "https://example.com/articles/html-metadata"
    assert summary["image"] == "https://example.com/images/cover.jpg"
    assert summary["lang"] == "en-US"
    assert summary["json_ld"]["@type"] == "Article"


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
    repo_root = Path(__file__).resolve().parent.parent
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


def test_tier1_steps_python():
    html = """
    <div id="item" class="card hot" data-sku="A1">
      <span class="price">$1,050.25</span>
      <span class="qty">4</span>
      <a class="go" href="/p/9?id=9&utm_source=x">Link</a>
      <p class="raw">Hello <b>World</b></p>
    </div>
    """
    s = sp.ScraperPy()
    s.select(".price").text().parse_number(key="price")
    s.select(".qty").text().set("qty", type="int")
    s.select("a.go").attr("href").resolve_url("https://shop.test/").strip_query(["id"]).set("url")
    s.select("p.raw").html().strip_tags().set("clean_text")
    s.select("#item").attrs(data_only=True)
    s.select("p.raw").text().replace({"World": "Python"}).hash("fnv1a64").set("hash")

    out = s.from_string(html)
    assert out["price"] == 1050.25
    assert isinstance(out["qty"], int) and out["qty"] == 4
    assert out["url"] == "https://shop.test/p/9?id=9"
    assert out["clean_text"] == "Hello World"
    assert out["data-sku"] == "A1"
    assert len(out["hash"]) == 16


def test_tier2_steps_python():
    html = """
    <html>
      <head>
        <title>PyTest Page</title>
        <meta property="og:type" content="website">
        <link rel="canonical" href="https://example.org/">
      </head>
      <body>
        <div id="box"><span data-code="X99">ok</span></div>
        <table><tr><th>Item</th><th>Qty</th></tr><tr><td>Pen</td><td>5</td></tr></table>
        <span class="dt">2026-11-19T12:30:00Z</span>
        <span class="acc">Résumé</span>
        <ul class="opts"><li>Laptop</li><li>Laptoop</li><li>Desk</li></ul>
      </body>
    </html>
    """
    s = sp.ScraperPy()
    s.select("head").extract_meta("meta")
    s.select("#box").xpath(".//span", attr="data-code").set("code")
    if hasattr(sp.ScraperPy, "xpath3"):
        s.select("#box").xpath3("string-join(.//span/text(), ',')").set("joined_text")
    s.select("table").table("tbl", header=True, normalize_headers=True)
    s.select(".dt").text().parse_date(output="unix", key="ts")
    s.select(".acc").text().unicode_normalize("NFKD").strip_accents().set("ascii")
    s.select(".opts").find_all("li", sp.Value.Text).fuzzy_filter("Laptop", threshold=0.85, sort_by_score=True).set("best")
    s.select(".opts").find_all("li", sp.Value.Text).similarity("Laptop", algo="jaro_winkler", key="scores")

    out = s.from_string(html)
    assert out["meta"]["title"] == "PyTest Page"
    assert out["meta"]["og:type"] == "website"
    assert out["meta"]["canonical"] == "https://example.org/"
    assert out["code"] == "X99"
    if hasattr(sp.ScraperPy, "xpath3"):
        assert out["joined_text"] == "ok"
    assert out["tbl"] == [{"item": "Pen", "qty": "5"}]
    assert out["ts"] == 1795091400
    assert out["ascii"] == "Resume"
    assert out["best"] == ["Laptop", "Laptoop"]
    assert out["scores"][0] == 1.0


def test_dl_and_forms_python():
    html = """
    <html><body>
      <dl class="specs">
        <dt>CPU Brand</dt><dd>AMD</dd>
        <dt>Ports</dt><dd>USB-C</dd><dd>HDMI</dd>
      </dl>
      <form action="/submit" method="post">
        <input type="hidden" name="csrf" value="abc"/>
        <select name="region">
          <option value="us" selected>US</option>
          <option value="eu">EU</option>
        </select>
      </form>
    </body></html>
    """
    s = sp.ScraperPy()
    s.select("dl.specs").dl("specs", normalize_keys=True)
    s.select("body").forms("forms", include_hidden=True, include_options=True, base_url="https://example.com")
    out = s.from_string(html)
    assert out["specs"] == {"cpu_brand": "AMD", "ports": ["USB-C", "HDMI"]}
    assert len(out["forms"]) == 1
    assert out["forms"][0]["action"] == "https://example.com/submit"
    assert out["forms"][0]["method"] == "POST"
    assert out["forms"][0]["fields"][0]["value"] == "abc"
    assert out["forms"][0]["fields"][1]["value"] == "us"
    assert len(out["forms"][0]["fields"][1]["options"]) == 2


def test_batch2_microdata_links_media_python():
    html = """
    <html>
      <head><link rel="next" href="/p2"/></head>
      <body>
        <div itemscope itemtype="https://schema.org/Book">
          <span itemprop="name">C++20</span>
        </div>
        <a href="/about">About</a>
        <img src="/cover.jpg" alt="Cover" srcset="/cover-2x.jpg 2x"/>
      </body>
    </html>
    """
    s = sp.ScraperPy()
    s.select("body").microdata("micro")
    s.select("html").extract_links("links", base_url="https://example.com")
    s.select("body").extract_media("media", base_url="https://example.com")
    out = s.from_string(html)
    assert out["micro"][0]["name"] == "C++20"
    assert out["links"]["pagination"]["next"] == "https://example.com/p2"
    assert out["media"][0]["src"] == "https://example.com/cover.jpg"
    assert out["media"][0]["srcset"][0]["weight"] == 2.0


def test_batch3_readability_python():
    html = """
    <html>
      <body>
        <nav><a href="/">Nav</a></nav>
        <article>
          <h1>Fast Parsing</h1>
          <p>Readability extraction strips navigation and focuses on the main prose content.</p>
        </article>
        <footer>Footer text</footer>
      </body>
    </html>
    """
    s = sp.ScraperPy()
    s.select("html").readability("article", include_html=False, include_headings=True)
    out = s.from_string(html)
    assert out["article"]["title"] == "Fast Parsing"
    assert "Readability extraction" in out["article"]["text"]
    assert "Footer text" not in out["article"]["text"]
    assert out["article"]["word_count"] > 5


@pytest.mark.skipif(not hasattr(sp.ScraperPy, "xpath3"), reason="Built without XSEL_USE_XPATH3")
def test_xpath3_python(capfd):
    html = "<ul><li data-id='1'>A</li><li data-id='2'>B</li></ul>"
    s = sp.ScraperPy()
    s.select("ul").xpath3("('a', 'b') => string-join('-')").set("joined")
    s.select("ul").xpath3(".//li", attr="data-id").set("ids")
    s.select("ul").xpath3("[1, [2, 3]]").set("arr")
    out = s.from_string(html)
    assert out["joined"] == "a-b"
    assert out["ids"] == ["1", "2"]
    assert out["arr"] == ["1", "2", "3"]

    with pytest.raises(Exception):
        sp.ScraperPy().select("ul").xpath3("///invalid[[[")

    bad_s = sp.ScraperPy()
    if sys.platform == "win32":
        bad_s.set_error_policy(sp.ErrorPolicy.CollectErrors)
    bad_out = bad_s.select("ul").xpath3("map { 'k': 'v' }").set("m").from_string(html)
    assert bad_out == {}
    if sys.platform != "win32":
        assert "FOTY0014" in capfd.readouterr().err
    else:
        assert any("FOTY0014" in err for err in bad_s.errors())


def test_decode_cf_email_python():
    html = """
    <html><body>
      <span class="__cf_email__" data-cfemail="f1989f979eb19489909c819d94df929e9c">[email&#160;protected]</span>
      <a class="mail" href="/cdn-cgi/l/email-protection#f1989f979eb19489909c819d94df929e9c">Mail</a>
    </body></html>
    """
    s = sp.ScraperPy()
    s.select("span.__cf_email__").attr("data-cfemail").decode_cf_email().set("email")
    s.select("a.mail").attr("href").decode_cf_email().set("href_email")
    out = s.from_string(html)
    assert out["email"] == "info@example.com"
    assert out["href_email"] == "info@example.com"


def test_python_bridge_edge_cases():
    # bool vs int distinction & 64-bit integer boundaries
    payload = {
        "b_true": True,
        "b_false": False,
        "i_zero": 0,
        "i_one": 1,
        "i64_min": -(2**63),
        "i64_max": 2**63 - 1,
        "u64_max": 2**64 - 1,
    }
    rt = sp.jmespath_eval(payload, "@")
    assert rt["b_true"] is True
    assert rt["b_false"] is False
    assert type(rt["i_zero"]) is int and rt["i_zero"] == 0
    assert type(rt["i_one"]) is int and rt["i_one"] == 1
    assert rt["i64_min"] == -(2**63)
    assert rt["i64_max"] == 2**63 - 1
    assert rt["u64_max"] == 2**64 - 1

    # Oversized int (> uint64_t max) & unsupported types must raise
    with pytest.raises(Exception):
        sp.jmespath_eval({"huge": 10**30}, "@")
    with pytest.raises(RuntimeError):
        sp.jmespath_eval({"bad": {1, 2, 3}}, "@")

    # Depth limit in python_to_json (MAX_JSON_DEPTH = 512)
    deep = 1
    for _ in range(550):
        deep = [deep]
    with pytest.raises(RuntimeError):
        sp.jmespath_eval(deep, "@")


def test_python_scraper_edge_cases():
    s_empty = sp.ScraperPy()
    s_empty.select("h1").text().set("title")
    assert s_empty.from_string("") == {}

    s_missing = sp.ScraperPy()
    s_missing.select("div").find(".missing", sp.Value.Text).set("v")
    assert s_missing.from_string("<div><span>ok</span></div>") == {}

    with pytest.raises(ValueError):
        sp.ScraperPy().select("div").regex_replace("[unclosed", "x")


def test_python_find_replace_and_regex_defaults():
    html = """
    <div class="box">
      <a class="lnk" href="/a?b=c">  One   Two  </a>
      <span class="txt">x-x-x</span>
      <span class="case">FOO foo</span>
    </div>
    """
    s = (
        sp.ScraperPy()
        .select(".box")
        .find("a.lnk")
        .set("link_text")
        .find("a.lnk", attr="href")
        .set("href")
        .find(".txt")
        .replace("x", "y")
        .set("rep_all")
        .find(".txt")
        .replace("x", "y", first_only=True)
        .set("rep_first")
        .find(".case")
        .regex_replace("foo", "bar")
        .set("rx_default")
        .find(".case")
        .regex_replace("foo", "bar", flags="icase")
        .set("rx_icase")
    )
    out = s.from_string(html)
    assert out["link_text"] == "One Two"
    assert out["href"] == "/a?b=c"
    assert out["rep_all"] == "y-y-y"
    assert out["rep_first"] == "y-x-x"
    assert out["rx_default"] == "FOO bar"
    assert out["rx_icase"] == "bar bar"


def test_python_json_parse_lenient():
    s = sp.ScraperPy()
    s.select("script").text().json_parse("data", lenient=True)
    out = s.from_string("<script>{unquoted: 'a' + 'b', n: 42, extra: undefined,}</script>")
    assert out["data"] == {"unquoted": "ab", "n": 42, "extra": None}

    # Merging into root dict when objname is empty
    s_root = sp.ScraperPy()
    s_root.select("script").text().json_parse(lenient=True)
    out_root = s_root.from_string("<script>{k: 'v', list: [1, 2,]}</script>")
    assert out_root == {"k": "v", "list": [1, 2]}


def test_python_module_parse_js_and_json_parse():
    # parse_js uses digger::parse_object directly
    js = "{unquoted: 'a' + 'b', n: 42, extra: undefined, list: [1, 2,]}"
    assert sp.parse_js(js) == {"unquoted": "ab", "n": 42, "extra": None, "list": [1, 2]}
    assert sp.parse_js("") is None

    # simplify=False disables '+' concatenation and other simplifications
    raw = sp.parse_js("{s: 'a' + 'b'}", simplify=False)
    assert raw == {"s": "a"}

    # json_parse strict by default (raises RuntimeError on non-JSON)
    assert sp.json_parse('{"a": 1, "b": [true, null]}') == {"a": 1, "b": [True, None]}
    with pytest.raises(RuntimeError):
        sp.json_parse(js)

    # json_parse with JSON options
    assert sp.json_parse('/* c */ {"a": 1,}', allow_comments=True, allow_trailing_comma=True) == {"a": 1}

    # json_parse with lenient=True delegates to digger::parse_object
    assert sp.json_parse(js, lenient=True) == {
        "unquoted": "ab",
        "n": 42,
        "extra": None,
        "list": [1, 2],
    }
    assert sp.json_parse("{s: 'a' + 'b'}", lenient=True, simplify=False) == {"s": "a"}

    # Empty or whitespace/punctuation-only input returns None in lenient/parse_js mode without throwing
    assert sp.parse_js("   ") is None
    assert sp.json_parse("", lenient=True) is None
    assert sp.json_parse(";;;", lenient=True) is None


def test_python_phase1_to_3_and_single_parse_document():
    html = """
    <html>
      <head>
        <script type="application/ld+json">{"@type": "VideoObject", "name": "Demo"}</script>
      </head>
      <body>
        <h1>  Fast   Scraper  </h1>
        <img class="pic" data-src="https://cdn.test/img.jpg" srcset="a.jpg 200w, b.jpg 800w" />
        <span class="views">1.2K</span>
        <span class="dur">01:30</span>
        <span class="dt">yesterday</span>
        <a class="lnk" href="https://example.com/v?id=1&utm_source=x">Go</a>
      </body>
    </html>
    """
    doc = sp.Document.from_string(html)
    s1 = (
        sp.ScraperPy()
        .select("html")
        .fields({
            "title": "h1",
            "cover": {"sel": "img.pic", "attr": ["src", "data-src"]},
            "has_pic": {"sel": "img.pic", "type": "exists"},
        })
        .find(".views").parse_number(compact=True, key="views")
        .find(".dur").parse_duration(key="dur_s")
        .find(".dt").parse_date(output="date", now="2026-11-20T12:00:00Z").set("posted")
        .find("img.pic", sp.Value.Attribute, "srcset").parse_srcset("largest").set("best_img")
        .find("a.lnk", sp.Value.Attribute, "href").strip_query(drop_params=["utm_*"]).set("clean_url")
        .extract_meta("meta", index_json_ld=True)
    )
    out1 = s1.from_document(doc)
    assert out1["title"] == "Fast Scraper"
    assert out1["cover"] == "https://cdn.test/img.jpg"
    assert out1["has_pic"] is True
    assert out1["views"] == 1200
    assert out1["dur_s"] == 90
    assert out1["posted"] == "2026-11-19"
    assert out1["best_img"] == "b.jpg"
    assert out1["clean_url"] == "https://example.com/v?id=1"
    assert out1["meta"]["json_ld_by_type"]["VideoObject"]["name"] == "Demo"

    s2 = sp.ScraperPy().select("h1").text().squish().set("heading")
    many = sp.scrape_many({"s1": s1, "s2": s2}, html)
    assert many["s1"] == out1
    assert many["s2"] == {"heading": "Fast Scraper"}

    # Ensure all_steps_showcase.dsl loads and executes cleanly in Python
    repo_root = Path(__file__).resolve().parent.parent
    showcase_scrapers = sp.load_scrapers(str(repo_root / "examples" / "all_steps_showcase.dsl"))
    assert {"dom_and_text", "urls_dates_unicode", "algorithms_and_matching",
            "types_tables_and_dict", "serialization", "json_transforms",
            "debug_trace"} <= set(showcase_scrapers.keys())
    showcase_html = (repo_root / "examples" / "all_steps_showcase.html").read_text(encoding="utf-8")
    dom_out = showcase_scrapers["dom_and_text"].from_string(showcase_html)
    assert "hero" in dom_out
    urls_out = showcase_scrapers["urls_dates_unicode"].from_string(showcase_html)
    assert urls_out["text_norm"]["slug"] == "cafe-resume-mechanical-gear"


def test_python_outer_html_rename_and_merge_keys():
    html = """
    <div class="card">
      <h1>Item</h1>
      <span class="t1">alpha</span>
      <span class="t2">beta</span>
    </div>
    """
    s = (
        sp.ScraperPy()
        .select("div.card")
        .outer_html()
        .set("markup")
        .find_all(".t1", sp.Value.Text)
        .set("tags_a")
        .find_all(".t2", sp.Value.Text)
        .set("tags_b")
        .rename_keys({"markup": "card_html"})
        .merge_keys(["tags_a", "tags_b"], "all_tags")
    )
    out = s.from_string(html)
    assert out["card_html"].startswith('<div class="card">')
    assert out["card_html"].endswith("</div>")
    assert out["all_tags"] == ["alpha", "beta"]
    assert "tags_a" not in out and "tags_b" not in out

    # Even-length list form for rename_keys
    s_list = (
        sp.ScraperPy()
        .select("div.card h1")
        .text()
        .set("old_name")
        .rename_keys(["old_name", "new_name"])
    )
    assert s_list.from_string(html) == {"new_name": "Item"}

    with pytest.raises(RuntimeError):
        sp.ScraperPy().rename_keys(["unpaired"])


def test_deobfuscation_and_hydration_steps():
    html = """
    <html>
      <head><style>.em::before { content: attr(data-u) "\\0040"; }</style></head>
      <body>
        <span class="rot">uryyb@rknzcyr.pbz</span>
        <span class="rev">moc.olleh@ih</span>
        <div class="vis">a<span style="display:none">noise</span><span class="em" data-u="b"></span>c</div>
        <script id="__NUXT_DATA__">[{"title": 1}, "NuxtOK"]</script>
        <script>self.__next_f.push([1, "0:{\\"msg\\":\\"RscOK\\"}\\n"])</script>
        <pre class="m3u8">#EXTM3U
#EXT-X-MEDIA-SEQUENCE:10
#EXT-X-KEY:METHOD=AES-128,URI="https://example.com/k"
#EXTINF:4.0,
seg.ts</pre>
      </body>
    </html>
    """
    s = (
        sp.ScraperPy()
        .select("body")
        .find("span.rot").rot13().set("rot")
        .find("span.rev").reverse_text().set("rev")
        .find("script#__NUXT_DATA__").parse_devalue("nuxt")
        .find_all("script").parse_rsc("rsc")
        .find("pre.m3u8", squish=False).parse_m3u8("hls")
    )
    out = s.from_string(html)
    assert out["rot"] == "hello@example.com"
    assert out["rev"] == "hi@hello.com"
    assert out["nuxt"] == {"title": "NuxtOK"}
    assert out["rsc"] == {"msg": "RscOK"}
    assert out["hls"]["segments"][0]["sequence"] == 10
    assert out["hls"]["segments"][0]["derived_iv"] == "0x0000000000000000000000000000000a"

    out_vis = sp.ScraperPy().select("div.vis").visible_text().set("vis").from_string(html)
    assert out_vis["vis"] == "ab@c"

    if hasattr(sp.ScraperPy, "decrypt_aes128"):
        import base64

        s_aes = (
            sp.ScraperPy()
            .select("span")
            .text()
            .decrypt_aes128(
                "2b7e151628aed2a6abf7158809cf4f3c",
                "000102030405060708090a0b0c0d0e0f",
                encoding="hex",
                unpad=False,
            )
            .base64_encode()
            .set("b64")
        )
        res = s_aes.from_string("<span>7649abac8119b246cee98e9b12e9197d</span>")
        assert base64.b64decode(res["b64"]) == bytes.fromhex(
            "6bc1bee22e409f96e93d7e117393172a"
        )

    # strict=False ignores malformed devalue/rsc/m3u8 payloads
    s_lenient = (
        sp.ScraperPy()
        .select("div.bad")
        .text()
        .parse_devalue("deval", strict=False)
        .parse_rsc("rsc_bad", strict=False)
        .parse_m3u8("m3u8_bad", strict=False)
    )
    assert s_lenient.from_string('<div class="bad">invalid</div>') == {}


def test_metadata_standards_and_post_processor():
    html = """
    <html lang="en">
      <head>
        <title>Py Meta</title>
        <meta property="og:title" content="OG Py">
        <meta property="og:image" content="/og.png">
        <meta name="citation_title" content="Py Paper">
        <meta name="citation_author" content="Ada Lovelace">
        <meta name="citation_doi" content="10.1000/py">
        <link rel="webmention" href="/wm">
      </head>
      <body vocab="https://schema.org/">
        <div itemscope itemtype="https://schema.org/Person"><span itemprop="name">Bob</span></div>
        <div typeof="Person"><span property="name">Ada</span></div>
        <article class="h-entry"><h1 class="p-name">Indie</h1></article>
        <span class="Z3988" title="ctx_ver=Z39.88-2004&amp;rft_val_fmt=info%3Aofi%2Ffmt%3Akev%3Amtx%3Ajournal&amp;rft.atitle=Z39"></span>
      </body>
    </html>
    """
    s = (
        sp.ScraperPy()
        .select("html")
        .extract_meta(key="meta", format="spec", resolve_urls=True, base_url="https://example.com/")
        .microdata(key="md", resolve_urls=True, base_url="https://example.com/", format="spec")
        .extract_links(key="links", base_url="https://example.com/", format="spec")
        .rdfa(key="rdfa", resolve_urls=True, base_url="https://example.com/", format="common")
        .microformats(key="mf2", base_url="https://example.com/", format="spec")
        .coins(key="coins", format="common")
        .format_metadata(profile="citation", source_key="meta", target_key="citation")
    )
    out = s.from_string(html)
    assert out["meta"]["open_graph"]["images"][0]["url"] == "https://example.com/og.png"
    assert out["md"]["items"][0]["properties"]["name"] == ["Bob"]
    assert out["links"]["discovery"]["webmention"] == "https://example.com/wm"
    assert out["rdfa"][0]["name"] == "Ada"
    assert out["mf2"]["items"][0]["properties"]["name"] == ["Indie"]
    assert out["coins"][0]["title"] == "Z39"
    assert out["citation"]["title"] == "Py Paper"
    assert out["citation"]["authors"] == ["Ada Lovelace"]
    assert out["citation"]["doi"] == "10.1000/py"


def test_insert_mode_and_insert_options_exhaustive():
    html = "<div><span>first</span><span>second</span></div>"

    # Overwrite
    ow = sp.InsertOptions()
    ow.mode = sp.InsertMode.Overwrite
    s_ow = sp.ScraperPy().select("div").find("span").set("v", ow).find("span").default("over").set("v", ow)
    # Use two sets on same key
    s_ow = sp.ScraperPy().select("div").default("a").set("v").default("b").set("v", ow)
    assert s_ow.from_string(html)["v"] == "b"

    # AppendToList + nested_path + allow_empty
    app = sp.InsertOptions()
    app.mode = sp.InsertMode.AppendToList
    app.nested_path = True
    app.allow_empty = True
    s_app = (
        sp.ScraperPy()
        .select("div")
        .default("one").set("meta.tags", app)
        .default("two").set("meta.tags", app)
        .default("").set("meta.empty", app)
    )
    res_app = s_app.from_string(html)
    assert res_app["meta"]["tags"] == ["one", "two"]
    assert "empty" in res_app["meta"]

    # UniqueSuffix
    us = sp.InsertOptions()
    us.mode = sp.InsertMode.UniqueSuffix
    s_us = sp.ScraperPy().select("div").default("x").set("k", us).default("y").set("k", us)
    res_us = s_us.from_string(html)
    assert res_us["k"] == "x"
    assert res_us["k_0"] == "y"

    # Merge
    mg = sp.InsertOptions()
    mg.mode = sp.InsertMode.Merge
    s_mg = (
        sp.ScraperPy()
        .select("div")
        .default('{"a": 1}').parse_js("obj", True, mg)
        .default('{"b": 2}').parse_js("obj", True, mg)
    )
    assert s_mg.from_string(html)["obj"] == {"a": 1, "b": 2}


def test_python_kwargs_value_enum_control_flow_and_untested_steps(tmp_path):
    # __version__
    assert isinstance(sp.__version__, str) and len(sp.__version__) > 0

    # Kwargs on AhoCorasick & free functions
    ac = sp.AhoCorasick()
    ac.add_pattern(pattern="foo")
    ac.build()
    assert ac.contains_any(text="foobar") is True
    assert ac.has_all(text="foobar") is True
    assert len(ac.search(text="foobar")) == 1

    assert sp.jmespath_eval(data={"a": {"b": 1}}, expr="a.b") == 1
    assert sp.jsonpath_query(data={"a": [{"b": 2}]}, expr="$.a[*].b") == [2]
    ok, errs = sp.json_schema_validate(data={"x": 1}, schema={"type": "object"})
    assert ok is True and errs == []
    parsed = sp.parse_dsl_string(dsl_content="s = Scraper().select('h1').text().set('t')")
    assert parsed["s"].from_string("<h1>Hi</h1>") == {"t": "Hi"}

    # Document.from_file & missing-file RuntimeError
    doc_file = tmp_path / "doc.html"
    doc_file.write_text("<h1>FileDoc</h1>", encoding="utf-8")
    doc = sp.Document.from_file(str(doc_file))
    assert sp.ScraperPy().select("h1").text().set("h").from_document(doc) == {"h": "FileDoc"}
    with pytest.raises(RuntimeError):
        sp.Document.from_file(str(tmp_path / "missing.html"))
    assert sp.ScraperPy().select("h1").text().set("h").from_file(str(tmp_path / "missing.html")) == {}
    with pytest.raises(RuntimeError):
        sp.load_scrapers(filepath=str(tmp_path / "missing.dsl"))

    # Value enum members, aliases, and invalid error
    html = """
    <div id="main" class="box primary" data-src="/a.png">
      <h1>Hello <span>Sub</span></h1>
      <p>Adj</p>
      <a href="https://ex.com:8080/p?q=1&u=2#f">link</a>
      <ul><li>b</li><li>a</li><li>a</li></ul>
      <script id="j">{"a": "1", "b": 2, "arr": [3, 1, 2]}</script>
      <script id="c">k,v\nx,1</script>
      <script id="js">var cfg = {x: 10};</script>
    </div>
    """
    s_val = (
        sp.ScraperPy()
        .select("#main")
        .find("h1", sp.Value.OwnText).set("own")
        .find("h1", sp.Value.ElementExists).set("el_ex")
        .find("#main", sp.Value.AttributeExists, "data-src").set("at_ex")
        .select("h1").find("p", "adjacent").set("adj")
        .select("#main")
        .extract_fields({
            "t": {"sel": "h1", "type": "own_text", "squish": True, "trim": True, "first": True},
            "n": {"sel": "#main", "attr": ["missing", "data-src"], "default": "d", "join": ","},
        })
    )
    v_res = s_val.from_string(html)
    assert v_res["own"] == "Hello"
    assert v_res["el_ex"] == "true"
    assert v_res["adj"] == "Adj"
    assert v_res["n"] == "/a.png"

    with pytest.raises((RuntimeError, ValueError)):
        sp.ScraperPy().select("div").find("h1", "not_a_value_type")
    with pytest.raises((RuntimeError, ValueError)):
        sp.ScraperPy().select("div").extract_fields({"bad": {"no_sel": 1}})
    with pytest.raises((RuntimeError, ValueError)):
        sp.ScraperPy().select("div").extract_fields({"bad": {"sel": "h1", "bogus_opt": 1}})

    # Control flow: save, restore, skip_if_exists, skip_if_empty, abort_if_exists, include
    base = sp.ScraperPy().select("h1").text(own_text=True).set("base_h1")
    cf = (
        sp.ScraperPy()
        .include(base)
        .select("#main", key="ctx")
        .save("s1")
        .restore("s1")
        .select("p").skip_if_exists("b").text().set("p_txt")
        .select("ul").skip_if_empty()
        .select("a").abort_if_exists("missing_tag")
    )
    cf_res = cf.from_string(html)
    assert cf_res["base_h1"] == "Hello "
    assert cf_res["p_txt"] == "Adj"

    # Untested ScraperPy steps batch
    s_steps = (
        sp.ScraperPy()
        .select("#main")
        .tag_name().set("tag")
        .select("#main").classes().join(",").set("cls")
        .select("#main").attrs(data_only=False).select("#main").html(outer=True).set("oh")
        .select("#main").attr(["missing", "data-src"]).set("fb_attr")
        .select("h1").text().normalize_whitespace().lower().prepend("[").append("]").set("lo")
        .select("h1").text().upper().substring(0, 5).reverse().set("up_rev")
        .select("h1").text().trim().split(" ").drop_empty().slice(0, 1).first(1).last(1).nth(0).set("sl")
        .select("h1").text().squish().base64_encode(urlsafe=True).base64_decode(urlsafe=True).set("b64")
        .select("h1").text().squish().hash("sha256").set("h256")
        .select("#j").text().json_parse("jd", strict=False).json_dump(pretty=False, source_key="jd").set("jdump")
        .select("#c").text().csv_parse("cd").csv_dump(source_key="cd").set("cdump")
        .select("#js").text().js_block("var cfg =").parse_js("cfg").set("raw_js")
        .select("#js").text().extract_js_block("var cfg =").set("eb")
        .select("a").attr("href").url_part("port").set("port")
        .select("a").attr("href").query_param("q").set("qp1")
        .select("a").attr("href").query_params({"u": "u_param"})
        .select("a").attr("href").filter_urls(allowed_schemes=["https"]).slugify().set("slg")
        .select("ul").find_all("li").unique(preserve_order=False).sort().deduplicate().count("cnt")
        .select("ul").find_all("li").regex_filter("a").regex_find_all("[a-z]").extract_many(["a"], True).append_to("ap")
        .select("h1").text().regex_extract("([A-Z]+)", 1, "i").regex_groups("(?P<w>[A-Za-z]+)").unescape().unescape_html().strip_comments().set("rx")
        .select("#main").default("42").to_int("ti").default("3.5").to_float("tf").default("true").to_bool("tb")
        .select("#main").default("url(https://ex.com/a.png)").css_url().set("cu")
        .select("#main").debug("PYDBG", False, False)
    )
    st_res = s_steps.from_string(html)
    assert st_res["tag"] == "div"
    assert st_res["cls"] == "box,primary"
    assert st_res["fb_attr"] == "/a.png"
    assert st_res["port"] == "8080"
    assert st_res["qp1"] == "1"
    assert st_res["u_param"] == "2"
    assert st_res["ti"] == 42
    assert st_res["tf"] == 3.5
    assert st_res["tb"] is True
    assert st_res["cu"] == "https://ex.com/a.png"
    assert sp.ScraperPy().select("#j").text().json_parse("j").jmespath("j.b").from_string(html) == 2
    assert sp.ScraperPy().select("#j").text().json_parse("j").jsonpath("$.j.b").from_string(html) == [2]

    # json_py_bridge: tuple, non-string dict keys, float/NaN/Inf/None round-trips, MAX_JSON_DEPTH
    assert sp.jmespath_eval((1, 2, 3), "[0]") == 1
    assert sp.jmespath_eval({1: "one"}, '"1"') == "one"
    assert sp.jmespath_eval({"n": None, "f": 1.5}, "@") == {"n": None, "f": 1.5}
    deep_py = {}
    cur = deep_py
    for _ in range(1100):
        nxt = {}
        cur["a"] = nxt
        cur = nxt
    with pytest.raises(RuntimeError):
        sp.jmespath_eval(deep_py, "a")


def test_metrics_strict_js_and_resource_caps():
    s = sp.ScraperPy()
    s.select("script").text().js_block("window.__STATE__ =").parse_js("state")
    res = s.from_string("<script>window.__STATE__ = {a: 1, b: 'ok'};</script>")
    assert res == {"state": {"a": 1, "b": "ok"}}
    m = s.metrics()
    assert m["js_block_attempts"] == 1
    assert m["js_block_hits"] == 1
    assert m["js_block_prefix_misses"] == 0
    assert m["parse_js_attempts"] == 1
    assert m["bytes_scanned"] > 0

    s.set_strict_js(True)
    assert s.strict_js is True
    s.set_error_policy(sp.ErrorPolicy.ThrowOnError)
    with pytest.raises(RuntimeError, match="prefix not found"):
        s.from_string("<script>var shifted = {a: 1};</script>")
    assert s.metrics()["js_block_prefix_misses"] == 1

    # Resource cap: max_digger_tokens discards partial output in non-strict mode
    cap_s = sp.ScraperPy()
    cap_s.set_max_digger_tokens(4)
    assert cap_s.max_digger_tokens == 4
    cap_s.select("script").text().parse_js("state")
    cap_res = cap_s.from_string("<script>{a: 1, b: 2, c: 3, d: 4}</script>")
    assert cap_res == {}
    assert cap_s.metrics()["parse_js_limit_exceeded"] == 1

    # Per-step strict=True
    strict_step = sp.ScraperPy()
    strict_step.set_error_policy(sp.ErrorPolicy.ThrowOnError)
    strict_step.select("script").text().js_block("missing =", strict=True)
    with pytest.raises(RuntimeError):
        strict_step.from_string("<script>var x = 1;</script>")


def test_phone_steps():
    if not hasattr(sp.ScraperPy, "format_phone"):
        pytest.skip("Built with XSEL_USE_PHONE=OFF")
    html = """
    <div>
      <p class="txt">Call (415) 555-2671 or +55 11 98765-4321; dup 415-555-2671</p>
      <a class="tel" href="tel:+1-415-555-0199">Call</a>
    </div>
    """
    out = (
        sp.ScraperPy()
        .select("div")
        .find("p.txt").extract_phones(default_country="US", style="e164", deduplicate=True).set("phones")
        .find("a.tel", sp.Value.Attribute, "href").format_phone(default_country="US", style="national").set("primary")
        .from_string(html)
    )
    assert out["phones"] == ["+14155552671", "+5511987654321"]
    assert out["primary"] == "(415) 555-0199"



def test_python_tdd_edge_cases(tmp_path):
    # 1. Document reuse across multiple independent scrapers
    doc = sp.Document.from_string("<div><h1>Title</h1><p class='price'>$19.99</p></div>")
    s1 = sp.ScraperPy().select("h1").text().set("title")
    s2 = sp.ScraperPy().select("p.price").text().parse_number(compact=False).set("price", type="float")
    assert s1.from_document(doc) == {"title": "Title"}
    assert s2.from_document(doc) == {"price": pytest.approx(19.99)}

    # 2. Document.from_file missing file raises RuntimeError
    with pytest.raises(RuntimeError):
        sp.Document.from_file(str(tmp_path / "does_not_exist.html"))

    # 3. ErrorPolicy.ThrowOnError raises on invalid JMESPath/JSONPath
    s_throw = sp.ScraperPy()
    s_throw.set_error_policy(sp.ErrorPolicy.ThrowOnError)
    s_throw.select("h1").jmespath("bad.")
    with pytest.raises(Exception):
        s_throw.from_string("<h1>x</h1>")

    # 4. json_query / jmespath_eval / jsonpath_query with unicode and large ints
    data = {"café": "espresso", "big": 9007199254740993, "items": [{"n": 1}, {"n": 2}]}
    assert sp.jmespath_eval(data, '"café"') == "espresso"
    assert sp.jmespath_eval(data, "big") == 9007199254740993
    assert sp.jsonpath_query(data, "$.items[?(@.n >= 2)].n") == [2]

    # 5. AhoCorasick empty input & clear/re-build reuse
    ac = sp.AhoCorasick()
    ac.add_pattern("foo")
    ac.build()
    assert ac.search("") == []
    assert not ac.contains_any("")
    ac.clear()
    ac.add_pattern("bar")
    ac.build()
    assert ac.has_all("barista")
    assert not ac.contains_any("foo")
