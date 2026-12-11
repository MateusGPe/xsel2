// @playground skip html=js_execution_and_mocking.html
js_spying_and_debugging = Scraper()
  .$("html") {
    js_mock("window.cfg.tier", "pro")
    | js_mock_fn("window.formatTag", "function(t) { return t.toUpperCase(); }")
    | js_mock_fetch("/api/price", 200, "{\"price\": 49.99}")
    | js_spy("window.formatTag")
    | js_spy("fetch")
    | exec_scripts("script.app")
    | exec_scripts("script.telemetry")
    | eval_js("document.querySelector('.title')?.textContent", key="title")
    | js_debug(key="trace")
    | js_shim_state("shim")
  }
