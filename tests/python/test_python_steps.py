from pathlib import Path
import subprocess
import sys
import pytest

import scraperpy as sp


def test_metadata_dsl_exhaustive():
    repo_root = Path(__file__).resolve().parent.parent.parent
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


@pytest.mark.skipif(
    not getattr(sp, "HAS_QUICKJS", True),
    reason="Built without QuickJS (XSEL_USE_QUICKJS=OFF)",
)
def test_quickjs_steps():
    html = """
    <html><body>
      <div id="root"></div>
      <script>
        window.__STATE__ = { ok: true, items: [10, 20] };
        const span = document.createElement("span");
        span.className = "js-out";
        span.textContent = "Hydrated";
        document.getElementById("root").appendChild(span);
      </script>
    </body></html>
    """
    out = (
        sp.ScraperPy()
        .exec_scripts("script")
        .find("span.js-out").set("label")
        .eval_js("window.__STATE__", "state")
        .from_string(html)
    )
    assert out["label"] == "Hydrated"
    assert out["state"] == {"ok": True, "items": [10, 20]}


@pytest.mark.skipif(
    not getattr(sp, "HAS_QUICKJS", True),
    reason="Built without QuickJS (XSEL_USE_QUICKJS=OFF)",
)
def test_quickjs_debug_and_mocks():
    html = """
    <html><body>
      <div id="app">init</div>
      <script>
        window.greet = (name) => "hi " + name;
      </script>
      <script>
        document.getElementById("app").setAttribute("data-ua", navigator.userAgent);
        console.log("py-log", window.greet("world"));
        const c = window.chrome;
      </script>
    </body></html>
    """
    s = sp.ScraperPy()
    s.set_js_debug(True)
    s.js_mock_value("navigator.userAgent", "PyTestBot/1.0")
    s.exec_scripts("script")
    s.js_spy("window.greet")
    s.eval_js("window.greet('py')", "greeted")
    s.eval_js("document.getElementById('app').getAttribute('data-ua')", "ua")

    out = s.from_string(html)
    assert out["ua"] == "PyTestBot/1.0"
    assert out["greeted"] == "hi py"

    rep = s.js_debug_report()
    assert len(rep["mutations"]) == 1
    assert len(rep["console_logs"]) == 1
    assert any(c["path"] == "window.greet" for c in rep["calls"])
    assert any(m["property"] == "chrome" for m in rep["missing_accesses"])


@pytest.mark.skipif(
    not getattr(sp, "HAS_QUICKJS", True),
    reason="Built without QuickJS (XSEL_USE_QUICKJS=OFF)",
)
def test_quickjs_needed_mocks_and_shim_state():
    html = """
    <html><body>
      <script>
        const key = window.apiConfig.secretKey;
        const ls = localStorage.getItem("auth");
        localStorage.setItem("saved", "yes");
        document.cookie = "session=s1";
        window.extracted = { ok: true };
        fetch("https://api.example.com/v1").catch(() => {});
      </script>
    </body></html>
    """
    s = sp.ScraperPy()
    s.set_js_debug(True, detect_mocks=True)
    s.exec_scripts("script")
    s.js_shim_state("shim")

    out = s.from_string(html)
    assert out["shim"]["local_storage"]["saved"] == "yes"
    assert out["shim"]["cookies"]["session"] == "s1"
    assert out["shim"]["window_globals"]["extracted"]["ok"] is True

    st = s.js_shim_state()
    assert st["local_storage"]["saved"] == "yes"
    needed = s.js_needed_mocks()
    assert any(m["kind"] == "fetch" and "api.example.com/v1" in m["key"] for m in needed)
    assert any(m["kind"] == "storage" and m["key"] == "auth" for m in needed)
    assert any(m["kind"] == "value" and "apiConfig" in m["path"] for m in needed)


def test_new_wave_steps_python_bindings():
    html = """
    <div class="card" data-id="99">
      <h1>Title</h1>
      <span class="url">HTTPS://Example.COM:443/p?b=2&a=1#top</span>
      <span class="price">R$ 1.250,75</span>
      <span class="size">2 GiB</span>
      <span class="dt">2025-05-01T10:00:00Z</span>
      <span class="txt">hello world</span>
      <ul><li>A</li><li>B</li></ul>
    </div>
    """
    s = (
        sp.ScraperPy()
        .select(".url")
        .text()
        .normalize_url()
        .set_query_param("page", "3")
        .set("url")
        .select(".price")
        .text()
        .parse_price(key="price")
        .select(".size")
        .text()
        .parse_bytes(unit="mib", key="size_mib")
        .select(".dt")
        .text()
        .format_date("%Y/%m/%d", key="dt")
        .select(".txt")
        .text()
        .truncate(5, "...")
        .set("trunc")
        .select(".txt")
        .closest(".card", attr="data-id")
        .set("card_id")
        .select(".card")
        .headings(key="headings")
        .select(".card")
        .lists(key="lists")
    )
    out = s.from_string(html)
    assert out["url"] == "https://example.com/p?a=1&b=2&page=3"
    assert out["price"]["currency"] == "BRL"
    assert abs(out["price"]["amount"] - 1250.75) < 1e-6
    assert abs(out["size_mib"] - 2048.0) < 1e-6
    assert out["dt"] == "2025/05/01"
    assert out["trunc"] == "hello..."
    assert out["card_id"] == "99"
    assert out["headings"][0]["text"] == "Title"
    assert out["lists"][0] == ["A", "B"]

    si_out = (
        sp.ScraperPy()
        .select("span.a").text().parse_number(key="a", si=True)
        .select("span.b").text().parse_number(key="b", si=True)
        .select("span.c").text().parse_number(key="c", si=True)
        .from_string('<span class="a">1.5k</span><span class="b">450m</span><span class="c">10µ</span>')
    )
    assert abs(si_out["a"] - 1500.0) < 1e-9
    assert abs(si_out["b"] - 0.45) < 1e-9
    assert abs(si_out["c"] - 1e-5) < 1e-12

    hardened = (
        sp.ScraperPy()
        .select("div.prices").text().split("|").parse_price(prefix="p_")
        .select("span.sz").text().parse_bytes(unit="bytes", key="sz")
        .select("a.u").attr("href").set_query_param("a", "3").set("u")
        .from_string(
            '<div class="prices">$10.50|€20,00</div>'
            '<span class="sz">1,024 KB</span>'
            '<a class="u" href="https://example.com/x?a=1&b=2&a=9">link</a>'
        )
    )
    assert hardened["p_amount"] == [10.5, 20.0]
    assert hardened["p_currency"] == ["USD", "EUR"]
    assert hardened["sz"] == 1024000
    assert hardened["u"] == "https://example.com/x?a=3&b=2"
