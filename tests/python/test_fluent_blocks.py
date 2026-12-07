import pytest
import scraperpy


HTML = """
<div class="catalog">
  <div class="card featured">
    <a class="link" href="https://shop.example.com/p/1?ref=home">Keyboard Pro</a>
    <span class="badge">In Stock</span>
    <span class="price">$199.00</span>
    <ul class="tags">
      <li>mechanical</li>
      <li>wireless</li>
    </ul>
  </div>
  <div class="card">
    <a class="link" href="https://blog.example.org/p/2?utm=1">Mouse Lite</a>
    <span class="price">Out of Stock</span>
    <ul class="tags">
      <li>ergonomic</li>
    </ul>
  </div>
</div>
"""


def test_tee_context_manager_and_callback():
    # Context manager form
    s1 = scraperpy.ScraperPy()
    s1.select("a.link").attr("href")
    with s1.tee() as b:
        b.url_part("host").set("domain")
    s1.strip_query().set("url")
    res1 = s1.from_string(HTML)
    assert res1 == [
        {"domain": "shop.example.com", "url": "https://shop.example.com/p/1"},
        {"domain": "blog.example.org", "url": "https://blog.example.org/p/2"},
    ]

    # Callback form (chained)
    s2 = (
        scraperpy.ScraperPy()
        .select("a.link")
        .attr("href")
        .tee(lambda b: b.url_part("host").set("domain"))
        .strip_query()
        .set("url")
    )
    assert s2.from_string(HTML) == res1


def test_each_nested_context_manager_and_callback():
    s1 = scraperpy.ScraperPy()
    s1.select("div.card")
    s1.find("a.link").squish().set("title")
    with s1.each("ul.tags li", key="tags") as b:
        b.text().squish().set("label")
    res1 = s1.from_string(HTML)
    assert res1 == [
        {
            "title": "Keyboard Pro",
            "tags": [{"label": "mechanical"}, {"label": "wireless"}],
        },
        {
            "title": "Mouse Lite",
            "tags": {"label": "ergonomic"},
        },
    ]

    s2 = (
        scraperpy.ScraperPy()
        .select("div.card")
        .find("a.link")
        .squish()
        .set("title")
        .each("ul.tags li", lambda b: b.text().squish().set("label"), key="tags")
    )
    assert s2.from_string(HTML) == res1


def test_when_exists_unless_exists_and_when_match():
    s = scraperpy.ScraperPy()
    s.select("div.card")
    s.find("a.link").squish().set("title")
    with s.when_exists(".badge") as b:
        b.find(".badge").squish().set("badge")
    with s.unless_exists(".badge") as b:
        b.default("no-badge").set("badge")
    s.find(".price").squish()
    with s.when_match(r"\$\d+") as b:
        b.parse_number(key="price")
    s.when_match(
        r"out of stock",
        lambda b: b.lower().replace("out of stock", "unavailable").set("status"),
        flags="i",
    )

    res = s.from_string(HTML)
    assert res == [
        {"title": "Keyboard Pro", "badge": "In Stock", "price": 199.0},
        {"title": "Mouse Lite", "badge": "no-badge", "status": "unavailable"},
    ]


def test_finalize_and_use():
    def extract_link(b):
        b.squish().set("title")

    s = scraperpy.ScraperPy()
    s.select("div.card").find("a.link").use(extract_link).find(".price").squish().set("raw_price")
    with s.finalize() as f:
        f.rename_keys({"raw_price": "price_label"})
        f.omit_keys(["raw_price"])

    res = s.from_string(HTML)
    assert res == [
        {"price_label": "$199.00", "title": "Keyboard Pro"},
        {"price_label": "Out of Stock", "title": "Mouse Lite"},
    ]

    # Callback form of finalize
    s2 = (
        scraperpy.ScraperPy()
        .select("div.card")
        .find("a.link")
        .use(extract_link)
        .find(".price")
        .squish()
        .set("raw_price")
        .finalize(lambda f: f.omit_keys(["raw_price"]))
    )
    assert s2.from_string(HTML) == [
        {"title": "Keyboard Pro"},
        {"title": "Mouse Lite"},
    ]


def test_select_inside_block_raises():
    s = scraperpy.ScraperPy()
    s.select("div.card")
    with pytest.raises(RuntimeError, match="Cannot call select\\(\\) inside a block"):
        with s.tee() as b:
            b.select(".a")
            b.select(".b")
