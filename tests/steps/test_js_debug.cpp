#include <catch2/catch_test_macros.hpp>
#include "scraper/js/js_debug.hpp"
#include "scraper/js/js_session.hpp"
#include <memory>
#include <string>
#include <vector>

using namespace scraper::js;

namespace {

struct RecordingSink final : JsTraceSink {
  std::vector<JsCallRecord> calls;
  std::vector<JsDomMutationRecord> mutations;
  std::vector<JsMissingAccessRecord> missing;
  std::vector<JsConsoleRecord> console_logs;

  void on_call(const JsCallRecord &r) override { calls.push_back(r); }
  void on_mutation(const JsDomMutationRecord &r) override {
    mutations.push_back(r);
  }
  void on_missing_access(const JsMissingAccessRecord &r) override {
    missing.push_back(r);
  }
  void on_console(const JsConsoleRecord &r) override {
    console_logs.push_back(r);
  }
};

} // namespace

TEST_CASE("JsDebugStore: records traces with monotonic seq, sink, and bounds",
          "[quickjs][debug]") {
  auto sink = std::make_shared<RecordingSink>();
  JsDebugConfig cfg = JsDebugConfig::all();
  cfg.max_trace_entries = 2;

  JsDebugStore store(cfg, sink);

  JsCallRecord c1;
  c1.path = "fetch";
  c1.args = jsoncons::json::array({"https://example.com"});
  c1.result = jsoncons::json(200);
  store.record_call(std::move(c1));

  JsDomMutationRecord m1;
  m1.op = "setAttribute";
  m1.target = "div#app";
  m1.name = "data-x";
  m1.new_value = "1";
  store.record_mutation(std::move(m1));

  JsMissingAccessRecord ma1;
  ma1.target = "window";
  ma1.property = "chrome";
  ma1.kind = "read";
  store.record_missing_access(std::move(ma1));

  JsConsoleRecord con1;
  con1.level = "warn";
  con1.args = jsoncons::json::array({"hello"});
  store.record_console(std::move(con1));

  // Exceeds max_trace_entries (2) for calls: 2nd call kept, 3rd dropped.
  JsCallRecord c2;
  c2.path = "gtag";
  c2.threw = true;
  c2.error = "boom";
  store.record_call(std::move(c2));

  JsCallRecord c3;
  c3.path = "dropped";
  store.record_call(std::move(c3));

  store.add_mocked_path("navigator.userAgent");
  store.add_mocked_path("navigator.userAgent"); // deduplicated

  JsDebugReport rep = store.report();
  REQUIRE(rep.calls.size() == 2);
  REQUIRE(rep.calls[0].seq == 1);
  REQUIRE(rep.calls[1].seq == 5);
  REQUIRE(rep.calls[1].threw);
  REQUIRE(rep.calls[1].error == "boom");
  REQUIRE(rep.dropped_entries == 1);

  REQUIRE(rep.mutations.size() == 1);
  REQUIRE(rep.mutations[0].seq == 2);
  REQUIRE(rep.missing_accesses.size() == 1);
  REQUIRE(rep.missing_accesses[0].seq == 3);
  REQUIRE(rep.console_logs.size() == 1);
  REQUIRE(rep.console_logs[0].seq == 4);
  REQUIRE(rep.mocked_paths == std::vector<std::string>{"navigator.userAgent"});

  REQUIRE(sink->calls.size() == 2);
  REQUIRE(sink->mutations.size() == 1);
  REQUIRE(sink->missing.size() == 1);
  REQUIRE(sink->console_logs.size() == 1);

  jsoncons::json j = rep.to_json();
  REQUIRE(j["calls"].size() == 2);
  REQUIRE(j["mutations"].size() == 1);
  REQUIRE(j["missing_accesses"].size() == 1);
  REQUIRE(j["console_logs"].size() == 1);
  REQUIRE(j["mocked_paths"].size() == 1);
  REQUIRE(j["dropped_entries"].as<size_t>() == 1);

  store.clear();
  REQUIRE(store.report().empty());
}

TEST_CASE("JsSession: mocking values, functions, and browser presets",
          "[quickjs][debug][mock]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='app'></div>"));
  auto session = make_js_session(doc.getNativeDoc());
  REQUIRE(session != nullptr);

  SECTION("mock_value sets nested dotted paths and document/navigator fields") {
    session->mock_value("navigator.userAgent", "CustomBot/1.0");
    session->mock_value("window.__STATE__.user.id", 42);
    session->mock_value("document.cookie", "session=abc");

    auto res = session->eval(
        "({ ua: navigator.userAgent, uid: window.__STATE__.user.id, ck: "
        "document.cookie })");
    REQUIRE(res.has_value);
    REQUIRE(res.value["ua"].as<std::string>() == "CustomBot/1.0");
    REQUIRE(res.value["uid"].as<int>() == 42);
    REQUIRE(res.value["ck"].as<std::string>() == "session=abc");
  }

  SECTION("mock_fn and mock_fn_return") {
    session->mock_fn("window.add", "(a, b) => a + b");
    session->mock_fn_return("window.api.version", "v2");

    auto res = session->eval(
        "({ sum: window.add(3, 4), ver: window.api.version() })");
    REQUIRE(res.has_value);
    REQUIRE(res.value["sum"].as<int>() == 7);
    REQUIRE(res.value["ver"].as<std::string>() == "v2");
  }

  SECTION("mock_fetch, mock_storage, mock_match_media, mock_now presets") {
    session->mock_fetch("https://api.example.com/items", 200,
                        R"({"ok":true,"count":3})",
                        jsoncons::json::object({{"content-type", "application/json"}}));
    session->mock_storage("localStorage", "token", "xyz");
    session->mock_match_media("(min-width: 800px)", true);
    session->mock_now(1700000000000.0);

    auto res = session->eval(R"JS(
      let fetched = null;
      fetch("https://api.example.com/items?page=1")
        .then(r => r.json())
        .then(d => { fetched = d; });
      ({
        tok: localStorage.getItem("token"),
        media: matchMedia("(min-width: 800px)").matches,
        otherMedia: matchMedia("(max-width: 400px)").matches,
        now: Date.now()
      })
    )JS");
    session->flush_events();
    auto fetched = session->eval("fetched");
    REQUIRE(res.value["tok"].as<std::string>() == "xyz");
    REQUIRE(res.value["media"].as<bool>() == true);
    REQUIRE(res.value["otherMedia"].as<bool>() == false);
    REQUIRE(res.value["now"].as<double>() == 1700000000000.0);
    REQUIRE(fetched.has_value);
    REQUIRE(fetched.value["ok"].as<bool>() == true);
    REQUIRE(fetched.value["count"].as<int>() == 3);
  }
}

TEST_CASE("JsSession: call spying, shim tracing, and console capture",
          "[quickjs][debug][spy]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='x'>hello</div>"));

  SECTION("explicit spy records args, return value, and thrown errors") {
    JsConfig cfg;
    cfg.debug.enabled = true;
    auto session = make_js_session(doc.getNativeDoc(), cfg);

    session->eval(R"JS(
      window.mul = (a, b) => a * b;
      window.fail = () => { throw new Error("bad_call"); };
    )JS");
    session->spy("window.mul");
    session->spy("window.fail");

    auto mul_res = session->eval("window.mul(6, 7)");
    REQUIRE(mul_res.value.as<int>() == 42);
    REQUIRE_THROWS(session->eval("window.fail()"));

    auto rep = session->debug_report();
    REQUIRE(rep.calls.size() == 2);
    REQUIRE(rep.calls[0].path == "window.mul");
    REQUIRE(rep.calls[0].args.size() == 2);
    REQUIRE(rep.calls[0].args[0].as<int>() == 6);
    REQUIRE(rep.calls[0].result.as<int>() == 42);
    REQUIRE_FALSE(rep.calls[0].threw);

    REQUIRE(rep.calls[1].path == "window.fail");
    REQUIRE(rep.calls[1].threw);
    REQUIRE(rep.calls[1].error.find("bad_call") != std::string::npos);
  }

  SECTION("trace_calls auto-instruments browser shims and capture_console logs") {
    JsConfig cfg;
    cfg.debug.enabled = true;
    cfg.debug.trace_calls = true;
    cfg.debug.capture_console = true;
    auto session = make_js_session(doc.getNativeDoc(), cfg);

    session->mock_storage("localStorage", "k", "v");
    session->eval(R"JS(
      localStorage.getItem("k");
      matchMedia("(min-width: 600px)");
      console.log("hi", 123);
      console.error("oops");
    )JS");

    auto rep = session->debug_report();
    REQUIRE(rep.console_logs.size() == 2);
    REQUIRE(rep.console_logs[0].level == "log");
    REQUIRE(rep.console_logs[0].args[0].as<std::string>() == "hi");
    REQUIRE(rep.console_logs[0].args[1].as<int>() == 123);
    REQUIRE(rep.console_logs[1].level == "error");

    bool saw_get_item = false;
    bool saw_match_media = false;
    for (const auto &c : rep.calls) {
      if (c.path == "localStorage.getItem") saw_get_item = true;
      if (c.path == "matchMedia") saw_match_media = true;
    }
    REQUIRE(saw_get_item);
    REQUIRE(saw_match_media);
  }
}

TEST_CASE("JsSession: DOM mutation log and real MutationObserver",
          "[quickjs][debug][dom]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='root' class='a'><span>old</span></div>"));

  JsConfig cfg;
  cfg.debug.enabled = true;
  cfg.debug.trace_dom_mutations = true;
  auto session = make_js_session(doc.getNativeDoc(), cfg);

  session->eval(R"JS(
    window.__observed = [];
    const obs = new MutationObserver((records) => {
      for (const r of records) {
        window.__observed.push({ type: r.type, attr: r.attributeName || "", op: r.op || "" });
      }
    });
    const root = document.getElementById("root");
    obs.observe(root, { attributes: true, childList: true, characterData: true, subtree: true });

    root.setAttribute("data-ready", "yes");
    root.className = "b";
    const p = document.createElement("p");
    p.textContent = "new";
    root.appendChild(p);
    root.removeAttribute("data-ready");
  )JS");
  session->flush_events();

  auto rep = session->debug_report();
  REQUIRE(rep.mutations.size() >= 5);
  REQUIRE(rep.mutations[0].op == "setAttribute");
  REQUIRE(rep.mutations[0].target.find("div#root") != std::string::npos);
  REQUIRE(rep.mutations[0].name == "data-ready");
  REQUIRE(rep.mutations[0].new_value == "yes");

  auto obs_res = session->eval("window.__observed");
  REQUIRE(obs_res.has_value);
  REQUIRE(obs_res.value.size() >= 4);
  REQUIRE(obs_res.value[0]["type"].as<std::string>() == "attributes");
  REQUIRE(obs_res.value[0]["attr"].as<std::string>() == "data-ready");
}

TEST_CASE("JsSession: missing access detection, modes, __xsel_debug__, and zero overhead",
          "[quickjs][debug][missing]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='app'>hi</div>"));

  SECTION("LogOnly records missing property reads and calls on window, document, navigator, and nodes") {
    JsConfig cfg;
    cfg.debug = JsDebugConfig::all(MissingAccessMode::LogOnly);
    auto session = make_js_session(doc.getNativeDoc(), cfg);

    session->eval(R"JS(
      const c = window.chrome;
      const w = navigator.webdriver;
      const el = document.getElementById("app");
      const missingNodeProp = el.nonExistentProp;
      try { window.missingFn(1, 2); } catch (_) {}
      try { document.missingDocMethod("a"); } catch (_) {}
    )JS");

    auto rep = session->debug_report();
    REQUIRE(rep.missing_accesses.size() >= 5);

    auto has_missing = [&](std::string_view tgt, std::string_view prop,
                           std::string_view kind) {
      for (const auto &m : rep.missing_accesses) {
        if (m.target.find(tgt) != std::string::npos && m.property == prop &&
            m.kind == kind) {
          return true;
        }
      }
      return false;
    };
    REQUIRE(has_missing("window", "chrome", "read"));
    REQUIRE(has_missing("navigator", "webdriver", "read"));
    REQUIRE(has_missing("node", "nonExistentProp", "read"));
    REQUIRE(has_missing("window", "missingFn", "read"));
    REQUIRE(has_missing("document", "missingDocMethod", "read"));
  }

  SECTION("AutoStub allows chained missing calls without throwing") {
    JsConfig cfg;
    cfg.debug = JsDebugConfig::all(MissingAccessMode::AutoStub);
    auto session = make_js_session(doc.getNativeDoc(), cfg);

    auto res = session->eval(R"JS(
      const anim = document.getElementById("app").animate([{opacity: 0}], 100);
      const ga = window.gtag("event", "view");
      ({ ok: true, animType: typeof anim })
    )JS");
    REQUIRE(res.value["ok"].as<bool>() == true);
    auto rep = session->debug_report();
    REQUIRE(rep.missing_accesses.size() >= 2);
    bool saw_call = false;
    for (const auto &m : rep.missing_accesses) {
      if (m.kind == "call" && m.property == "gtag") saw_call = true;
    }
    REQUIRE(saw_call);
  }

  SECTION("StrictThrow throws TypeError on missing property access") {
    JsConfig cfg;
    cfg.debug = JsDebugConfig::all(MissingAccessMode::StrictThrow);
    auto session = make_js_session(doc.getNativeDoc(), cfg);

    REQUIRE_THROWS(session->eval("window.nonExistentStrictProp"));
    auto rep = session->debug_report();
    REQUIRE(rep.missing_accesses.size() == 1);
    REQUIRE(rep.missing_accesses[0].property == "nonExistentStrictProp");
  }

  SECTION("__xsel_debug__ helper inspects report inline and off-mode has zero trace overhead") {
    JsConfig on_cfg;
    on_cfg.debug = JsDebugConfig::all();
    auto s_on = make_js_session(doc.getNativeDoc(), on_cfg);
    s_on->eval(R"JS(
      __xsel_debug__.mockValue("window.inlineMock", 99);
      console.log("inline");
    )JS");
    auto rep_js = s_on->eval("__xsel_debug__.report()");
    REQUIRE(rep_js.has_value);
    REQUIRE(rep_js.value["console_logs"].size() == 1);
    REQUIRE(rep_js.value["mocked_paths"].size() >= 1);

    JsConfig off_cfg;
    auto s_off = make_js_session(doc.getNativeDoc(), off_cfg);
    s_off->eval("const x = window.chrome; document.getElementById('app').innerHTML = '<b>1</b>';");
    REQUIRE(s_off->dom_mutation_count() == 1);
    REQUIRE(s_off->debug_report().empty());
  }
}

TEST_CASE("Slice 1: JsDebugStore needed_mocks deduplication, formatting, and JsShimState serialization",
          "[quickjs][debug][tdd]") {
  JsDebugConfig cfg = JsDebugConfig::detect_mocks();
  REQUIRE(cfg.enabled);
  REQUIRE(cfg.trace_missing_access);
  REQUIRE(cfg.missing_access_mode == MissingAccessMode::AutoStub);

  JsDebugStore store(cfg);
  store.record_missing_access({0, "window", "apiKey", "read", jsoncons::json::array()});
  store.record_missing_access({0, "window", "apiKey", "read", jsoncons::json::array()});
  store.record_missing_access({0, "window.gtag", "", "call", jsoncons::json::array({"event", "view"})});
  auto make_nm = [](std::string k, std::string t, std::string key, std::string p) {
    JsNeededMockRecord r;
    r.kind = std::move(k);
    r.target = std::move(t);
    r.key = std::move(key);
    r.path = std::move(p);
    return r;
  };
  store.record_needed_mock(make_nm("fetch", "fetch", "https://api.example.com/v1", "https://api.example.com/v1"));
  store.record_needed_mock(make_nm("storage", "localStorage", "auth_token", "localStorage.auth_token"));
  store.record_needed_mock(make_nm("cookie", "document.cookie", "", "document.cookie"));
  store.record_needed_mock(make_nm("match_media", "matchMedia", "(prefers-color-scheme: dark)", "(prefers-color-scheme: dark)"));
  store.record_needed_mock(make_nm("global_error", "globalThis", "myMissingGlobal", "window.myMissingGlobal"));

  JsDebugReport rep = store.report();
  REQUIRE(rep.needed_mocks.size() == 7);
  REQUIRE(rep.needed_mocks[0].kind == "value");
  REQUIRE(rep.needed_mocks[0].count == 2);
  REQUIRE(rep.needed_mocks[0].suggested_dsl.find("js_mock(\"window.apiKey\"") != std::string::npos);
  REQUIRE(rep.needed_mocks[0].suggested_python.find("js_mock_value(\"window.apiKey\"") != std::string::npos);
  REQUIRE(rep.needed_mocks[0].suggested_cli.find("--js-mock window.apiKey=") != std::string::npos);

  REQUIRE(rep.needed_mocks[1].kind == "fn");
  REQUIRE(rep.needed_mocks[1].suggested_dsl.find("js_mock_fn(\"window.gtag\"") != std::string::npos);

  REQUIRE(rep.needed_mocks[2].kind == "fetch");
  REQUIRE(rep.needed_mocks[2].suggested_dsl.find("js_mock_fetch(\"https://api.example.com/v1\"") != std::string::npos);

  REQUIRE(rep.needed_mocks[3].kind == "storage");
  REQUIRE(rep.needed_mocks[3].suggested_python.find("initial_local_storage") != std::string::npos);

  REQUIRE(rep.needed_mocks[4].kind == "cookie");
  REQUIRE(rep.needed_mocks[4].suggested_python.find("initial_cookies") != std::string::npos);

  REQUIRE(rep.needed_mocks[5].kind == "match_media");
  REQUIRE(rep.needed_mocks[5].suggested_dsl.find("matchMedia") != std::string::npos);

  REQUIRE(rep.needed_mocks[6].kind == "global_error");
  REQUIRE(rep.needed_mocks[6].suggested_dsl.find("js_mock(\"window.myMissingGlobal\"") != std::string::npos);

  jsoncons::json rep_json = rep.to_json();
  REQUIRE(rep_json.contains("needed_mocks"));
  REQUIRE(rep_json["needed_mocks"].size() == 7);

  JsShimState state;
  REQUIRE(state.empty());
  state.local_storage["token"] = "abc";
  state.cookies["sid"] = "123";
  state.location_href = "https://example.com/app";
  state.history_length = 2;
  state.history_state = jsoncons::json::object({{"page", 2}});
  state.fetch_requests.push_back({"https://example.com/api", "POST", jsoncons::json::object(), "{\"x\":1}", true});
  state.beacons.push_back({"https://example.com/beacon", "ping"});
  state.window_globals.insert_or_assign("customVal", 42);
  state.extra["custom_provider"] = jsoncons::json::object({{"ok", true}});
  REQUIRE_FALSE(state.empty());

  jsoncons::json sj = state.to_json();
  REQUIRE(sj["local_storage"]["token"] == "abc");
  REQUIRE(sj["cookies"]["sid"] == "123");
  REQUIRE(sj["location_href"] == "https://example.com/app");
  REQUIRE(sj["history_length"] == 2);
  REQUIRE(sj["history_state"]["page"] == 2);
  REQUIRE(sj["fetch_requests"].size() == 1);
  REQUIRE(sj["beacons"].size() == 1);
  REQUIRE(sj["window_globals"]["customVal"] == 42);
  REQUIRE(sj["extra"]["custom_provider"]["ok"] == true);
}

TEST_CASE("Slice 2 & 3: QuickJsSession recovers shim_state and detects shim/error needed mocks",
          "[quickjs][debug][tdd]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><div id='app'></div></body></html>"));

  JsConfig cfg;
  cfg.url = "https://example.com/start";
  cfg.debug = JsDebugConfig::detect_mocks();
  auto session = make_js_session(doc.getNativeDoc(), cfg);
  session->mock_fetch("/mocked", 200, "{\"ok\":true}");

  session->eval(R"JS(
    const c0 = document.cookie;
    document.cookie = "sid=xyz; path=/";
    const lsMiss = localStorage.getItem("missing_ls");
    const ssMiss = sessionStorage.getItem("missing_ss");
    localStorage.setItem("k1", "v1");
    sessionStorage.setItem("s1", "v2");
    matchMedia("(prefers-color-scheme: dark)");
    history.pushState({ step: 2 }, "", "/next");
    performance.mark("hydrated");
    navigator.sendBeacon("https://track.example.com/e", "payload");
    fetch("https://api.example.com/mocked");
    fetch("https://api.example.com/unmocked", { method: "POST", body: '{"a":1}' }).catch(() => {});
    window.myAppData = { ready: true, items: [1, 2] };
  )JS");
  session->flush_events();

  JsShimState st = session->shim_state();
  REQUIRE(st.local_storage.at("k1") == "v1");
  REQUIRE(st.session_storage.at("s1") == "v2");
  REQUIRE(st.cookies.at("sid") == "xyz");
  REQUIRE(st.location_href == "https://example.com/next");
  REQUIRE(st.history_length == 2);
  REQUIRE(st.history_state["step"] == 2);
  REQUIRE(st.fetch_requests.size() == 2);
  REQUIRE(st.fetch_requests[0].matched == true);
  REQUIRE(st.fetch_requests[1].matched == false);
  REQUIRE(st.fetch_requests[1].method == "POST");
  REQUIRE(st.fetch_requests[1].body == "{\"a\":1}");
  REQUIRE(st.beacons.size() == 1);
  REQUIRE(st.beacons[0].url == "https://track.example.com/e");
  REQUIRE(st.beacons[0].data == "payload");
  REQUIRE(st.performance_entries.size() == 1);
  REQUIRE(st.window_globals["myAppData"]["ready"] == true);

  JsDebugReport rep = session->debug_report();
  auto has_needed = [&](std::string_view kind, std::string_view key) {
    for (const auto &nm : rep.needed_mocks) {
      if (nm.kind == kind && nm.key == key) return true;
    }
    return false;
  };
  REQUIRE(has_needed("fetch", "https://api.example.com/unmocked"));
  REQUIRE(has_needed("storage", "missing_ls"));
  REQUIRE(has_needed("storage", "missing_ss"));
  REQUIRE(has_needed("cookie", ""));
  REQUIRE(has_needed("match_media", "(prefers-color-scheme: dark)"));

  REQUIRE_THROWS(session->eval("totallyUndeclaredGlobalVar + 1"));
  JsDebugReport rep_err = session->debug_report();
  bool has_ref_err = false;
  for (const auto &nm : rep_err.needed_mocks) {
    if (nm.kind == "global_error" && nm.key == "totallyUndeclaredGlobalVar") {
      has_ref_err = true;
    }
  }
  REQUIRE(has_ref_err);
}

TEST_CASE("JsDebug hardening: bounded needed_mocks, quote_str escaping, primitive intermediate mock",
          "[quickjs][debug][hardening]") {
  // needed_mocks must be bounded (<= 4096) even if many distinct properties are accessed
  JsDebugConfig cfg = JsDebugConfig::detect_mocks();
  JsDebugStore store(cfg);
  for (int i = 0; i < 5000; ++i) {
    JsNeededMockRecord r;
    r.kind = "value";
    r.target = "window";
    r.key = "k_" + std::to_string(i);
    r.path = "window.k_" + std::to_string(i);
    store.record_needed_mock(r);
  }
  const JsDebugReport rep = store.report();
  CHECK(rep.needed_mocks.size() <= 4096);

  // quote_str in suggested_cli / suggested_dsl must escape single quotes & newlines
  JsDebugStore esc_store(cfg);
  JsNeededMockRecord r;
  r.kind = "storage";
  r.target = "localStorage";
  r.key = "a'b\nc";
  r.path = "localStorage.a'b\nc";
  esc_store.record_needed_mock(r);
  const auto esc_rep = esc_store.report();
  REQUIRE(esc_rep.needed_mocks.size() == 1);
  CHECK(esc_rep.needed_mocks[0].suggested_cli.find('\n') == std::string::npos);

  // Primitive intermediate path in apply_mock must throw instead of silently failing
  Document doc;
  REQUIRE(doc.parseMemory("<html><body></body></html>"));
  auto sess = make_js_session(doc.getNativeDoc());
  MockValueSpec m1{"window.prim", jsoncons::json(123)};
  sess->apply_mock(m1);
  MockValueSpec m2{"window.prim.nested", jsoncons::json("x")};
  CHECK_THROWS_AS(sess->apply_mock(m2), std::runtime_error);
}
