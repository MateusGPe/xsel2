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
