from pathlib import Path
import subprocess
import sys
import pytest

import scraperpy as sp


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
    repo_root = Path(__file__).resolve().parent.parent.parent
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


def test_python_kwargs_value_enum_control_flow_and_untested_steps(tmp_path):
    # __version__, HAS_QUICKJS, DOM_BACKEND
    assert isinstance(sp.__version__, str) and len(sp.__version__) > 0
    assert isinstance(sp.HAS_QUICKJS, bool)
    assert sp.DOM_BACKEND in ("lexbor", "libxml2")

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


def test_block_context_lifetime_and_errors():
    # Arrange: retain sub-scraper reference beyond callback return (must not UAF)
    saved = []
    s = sp.ScraperPy()
    s.select("ul").each(
        "li", lambda b: saved.append(b) or b.text().set("v"), "items"
    )

    # Act: mutating retained sub-scraper after callback returned must not crash
    saved[0].trim()
    out = s.from_string("<ul><li>a</li><li>b</li></ul>")

    # Assert
    assert out["items"] == [{"v": "a"}, {"v": "b"}]

    # Exception inside `with` block must not commit partial steps
    s2 = sp.ScraperPy()
    s2.select("div")
    with pytest.raises(ValueError):
        with s2.tee() as b:
            b.text().set("v")
            raise ValueError("boom")
    assert s2.from_string("<div>hello</div>") == {}

    # select() inside a block must raise RuntimeError
    s3 = sp.ScraperPy()
    with pytest.raises(RuntimeError):
        with s3.tee() as b:
            b.select("p")
            b.select("span")


def test_python_bindings_validation_and_multithreaded_gil():
    from concurrent.futures import ThreadPoolExecutor

    # Invalid missing_access_mode in set_js_debug
    with pytest.raises((ValueError, RuntimeError)):
        sp.ScraperPy().set_js_debug(missing_access_mode="bogus_mode")

    # Invalid CSV delimiter (empty or multi-char)
    with pytest.raises((ValueError, RuntimeError)):
        sp.ScraperPy().csv_parse(delimiter="")
    with pytest.raises((ValueError, RuntimeError)):
        sp.ScraperPy().csv_parse(delimiter="ab")

    # Non-callable passed to tee()
    with pytest.raises(TypeError):
        sp.ScraperPy().tee(123)

    # dict passed to attr() / py_str_or_list
    with pytest.raises(TypeError):
        sp.ScraperPy().select("a").attr({"href": 1})

    # Multithreaded GIL release safety for ScraperPy and AhoCorasick
    ac = sp.AhoCorasick()
    ac.add_pattern("needle")
    ac.build()

    def worker(i: int):
        s = sp.ScraperPy().select("p").text().set("p")
        out = s.from_string(f"<p>item {i}</p>")
        assert out == {"p": f"item {i}"}
        assert ac.contains_any(f"haystack needle {i}") is True
        return i

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(worker, range(20)))
    assert results == list(range(20))
