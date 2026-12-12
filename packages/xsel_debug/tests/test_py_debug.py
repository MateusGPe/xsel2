import _scraperpy_debug as dbg


def test_py_debug_session_run_dsl():
    dsl = """
    p = Scraper()
      | $("div.item", "items") {
          find("h2") | trim | lower -> "title"
          | inspect_node("item")
        }
    """
    html = '<div class="item"><h2>  Widget  </h2></div>'

    sess = dbg.DebugSession()
    sess.set_config(enabled=True, capture_values_diff=True, capture_dict_diff=True)
    out = sess.run_dsl(dsl, html, scraper_name="p")

    assert out["items"]["title"] == "widget"
    rep = sess.report()
    assert rep["total_steps"] > 0
    assert rep["total_errors"] == 0
    assert "ScraperRun" in sess.pretty_text()


def test_py_debug_breakpoint_handler():
    dsl = 'p = Scraper() | $("p") { text | breakpoint("bp1") | trim -> "v" }'
    html = "<p>  ok  </p>"

    hits = []

    def on_break(view):
        hits.append(view["name"])
        return "continue"

    sess = dbg.DebugSession()
    sess.set_breakpoint_handler(on_break)
    out = sess.run_dsl(dsl, html)

    assert out["v"] == "ok"
    assert hits == ["bp1"]


def test_scraperpy_reexports_debug_session():
    import scraperpy

    assert scraperpy.HAS_DEBUG_TRACE is True
    assert scraperpy.DebugSession is dbg.DebugSession
    assert scraperpy.__version__ == "0.8.1rc1"


def test_py_debug_breakpoint_receives_slots_and_rejects_ambiguous_scraper():
    import pytest
    import _scraperpy_debug as dbg

    seen = []

    def on_break(view):
        seen.append(view)
        return "continue"

    sess = dbg.DebugSession()
    sess.set_breakpoint_handler(on_break)
    dsl = 's = Scraper() | $("p") { text | save("saved") | breakpoint() -> "v" }'
    sess.run_dsl(dsl, "<p>hello</p>")
    assert len(seen) >= 1
    assert "slots" in seen[0]
    assert seen[0]["slots"].get("saved") == ["hello"]

    # Ambiguous multi-scraper DSL without scraper_name must raise
    multi = 'a = Scraper() | $("p") { text -> "x" }; b = Scraper() | $("p") { text -> "y" };'
    with pytest.raises(Exception):
        sess.run_dsl(multi, "<p>hello</p>")
