// @playground skip
js_execution = Scraper()
  .$("html") {
    js_mock("window.cfg.tier", "pro")
    | js_mock_fn("window.formatTag", "function(t) { return t.toUpperCase(); }")
    | js_mock_fetch("/api/price", 200, "{\"price\": 49.99}")
    | js_spy("window.formatTag")
    | exec_scripts("script")
    | eval_js("document.querySelector('.title')?.textContent", key="title")
    | eval_js("document.querySelector('.price')?.textContent", key="price")
    | js_debug(key="js_trace")
  }
