"""QuickJS execution, mocking, spying, and debugging examples."""

import json
import scraperpy as sp
from _helpers import load_topic

html, scrapers = load_topic(
    "js_execution_and_mocking",
    ["js_execution_and_mocking", "js_spying_and_debugging"],
)

# 1. Verify js_execution_and_mocking.dsl
d_exec = scrapers["js_execution_and_mocking"].from_string(html)
assert d_exec["title"] == "Widget ([PRO])", d_exec
assert d_exec["price"] == "49.99", d_exec
assert d_exec["status"] == "hydrated", d_exec
assert d_exec["items"] == ["alpha", "beta"], d_exec
assert d_exec["summary"] == "Widget ([PRO]):49.99", d_exec

# 2. Verify js_spying_and_debugging.dsl
d_dbg = scrapers["js_spying_and_debugging"].from_string(html)
assert d_dbg["title"] == "Widget (PRO)", d_dbg
trace = json.loads(d_dbg["trace"]) if isinstance(d_dbg["trace"], str) else d_dbg["trace"]
assert len(trace.get("calls", [])) >= 2, trace
assert "window.cfg.tier" in trace.get("mocked_paths", []), trace

# 3. Verify fluent ScraperPy parity for all 7 QuickJS steps + set_js_debug(True)
py_scraper = sp.ScraperPy()
py_scraper.set_js_timeout_ms(1000)
py_scraper.set_js_memory_limit(16 * 1024 * 1024)
py_scraper.set_js_url("https://example.test/product")
py_scraper.set_js_browser_shims(True)
py_scraper.set_js_debug(True)
py_scraper.js_mock_fn("window.formatTag", "function(t) { return '[' + t.toUpperCase() + ']'; }")
py_scraper.js_mock_fetch("/api/price", 200, '{"price": 49.99, "currency": "USD"}')
py_res = (
    py_scraper
    .select("html")
    .js_mock("window.cfg", {"tier": "pro", "discount": 0.15})
    .js_spy("window.formatTag")
    .js_spy("fetch")
    .exec_scripts("script.app", ignore_errors=False)
    .exec_scripts("script.telemetry", ignore_errors=False)
    .exec_scripts("script.broken", ignore_errors=True)
    .eval_js("document.querySelector('.title')?.textContent", "title")
    .eval_js("document.querySelector('.price')?.textContent", "price")
    .js_debug("trace")
    .from_string(html)
)
assert py_res["title"] == "Widget ([PRO])", py_res
assert py_res["price"] == "49.99", py_res
py_trace = json.loads(py_res["trace"]) if isinstance(py_res["trace"], str) else py_res["trace"]
assert len(py_trace.get("calls", [])) >= 2, py_trace
assert len(py_trace.get("mutations", [])) >= 1, py_trace
assert any("telemetry:start" in str(c) for c in py_trace.get("console_logs", [])), py_trace

# 4. Verify config getters, pre-run mocking/spying, shim config/state, and debug reports
cfg_scraper = sp.ScraperPy()
cfg_scraper.set_strict_js(True)
assert cfg_scraper.strict_js is True
cfg_scraper.set_max_scan_bytes(1024 * 1024)
assert cfg_scraper.max_scan_bytes == 1024 * 1024
cfg_scraper.set_max_digger_tokens(5000)
assert cfg_scraper.max_digger_tokens == 5000

cfg_scraper.set_js_browser_shims(True)
cfg_scraper.set_js_shim_config({
    "initial_local_storage": {"theme": "dark"},
    "user_agent": "xsel2-example/1.0",
})
cfg_scraper.set_js_debug(True, detect_mocks=True)
cfg_scraper.js_mock_value("window.cfg", {"tier": "pro", "discount": 0.15})
cfg_scraper.js_mock_fn("window.formatTag", "function(t) { return '[' + t.toUpperCase() + ']'; }")
cfg_scraper.js_mock_fetch("/api/price", 200, '{"price": 49.99, "currency": "USD"}')
cfg_scraper.add_js_spy("window.formatTag")

cfg_res = (
    cfg_scraper
    .select("html")
    .exec_scripts("script.app", ignore_errors=False)
    .eval_js("localStorage.getItem('theme')", "theme")
    .eval_js("localStorage.setItem('visited', '1'); 'ok'", "ls_status")
    .js_shim_state("shim")
    .from_string(html)
)
assert cfg_res["theme"] == "dark", cfg_res
assert cfg_res["ls_status"] == "ok", cfg_res
assert cfg_res["shim"]["local_storage"]["visited"] == "1", cfg_res
report = cfg_scraper.js_debug_report()
assert isinstance(report, dict) and "calls" in report, report
needed = cfg_scraper.js_needed_mocks()
assert isinstance(needed, list), needed
shim_state = cfg_scraper.js_shim_state()
assert isinstance(shim_state, dict), shim_state

print("js_execution_and_mocking: ALL ASSERTIONS PASSED")
