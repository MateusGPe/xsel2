// @playground skip
js_execution_and_mocking = Scraper()
  .$("html") {
    js_mock("window.cfg", { tier: "pro", discount: 0.15 })
    | js_mock_fn("window.formatTag", "function(t) { return '[' + t.toUpperCase() + ']'; }")
    | js_mock_fetch("/api/price", 200, "{\"price\": 49.99, \"currency\": \"USD\"}")
    | exec_scripts("script.app")
    | exec_scripts("script.broken", ignore_errors=true)
    | eval_js("document.querySelector('.title')?.textContent", key="title")
    | eval_js("document.querySelector('.price')?.textContent", key="price")
    | eval_js("document.querySelector('.title')?.getAttribute('data-status')", key="status")
    | eval_js("Array.from(document.querySelectorAll('#dynamic-list li')).map(n => n.textContent)")
    | set("items")
    | eval_js("dict.title + ':' + dict.price", key="summary")
  }
