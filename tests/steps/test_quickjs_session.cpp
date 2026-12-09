#include <catch2/catch_test_macros.hpp>
#include "scraper/js/js_session.hpp"
#include <lxml2-query.h>
#include <stdexcept>
#include <string>
#include <vector>

using scraper::js::JsConfig;
using scraper::js::JsEvalBindings;
using scraper::js::JsEvalResult;
using scraper::js::make_js_session;

TEST_CASE("QuickJsSession: evaluates expressions and round-trips JSON",
          "[quickjs]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div></div>"));
  auto session = make_js_session(doc.getNativeDoc());
  REQUIRE(session != nullptr);

  SECTION("undefined returns has_value == false") {
    JsEvalResult res = session->eval("undefined");
    REQUIRE_FALSE(res.has_value);
  }

  SECTION("primitives, arrays, and nested objects") {
    JsEvalResult res = session->eval(R"(({
      n: 42,
      f: 3.5,
      b: true,
      s: "hello",
      nil: null,
      arr: [1, "two", {ok: false}]
    }))");
    REQUIRE(res.has_value);
    REQUIRE(res.value["n"].as<int64_t>() == 42);
    REQUIRE(res.value["f"].as<double>() == 3.5);
    REQUIRE(res.value["b"].as<bool>() == true);
    REQUIRE(res.value["s"].as<std::string>() == "hello");
    REQUIRE(res.value["nil"].is_null());
    REQUIRE(res.value["arr"].size() == 3);
    REQUIRE(res.value["arr"][2]["ok"].as<bool>() == false);
  }

  SECTION("values and dict bindings are accessible in eval") {
    std::vector<std::string> values = {"10", "20"};
    jsoncons::json dict = jsoncons::json::object();
    dict.insert_or_assign("currency", "USD");

    JsEvalBindings bindings;
    bindings.values = &values;
    bindings.dict = &dict;

    JsEvalResult res = session->eval(
        "({ total: values.reduce((a, b) => a + Number(b), 0), cur: dict.currency })",
        bindings);
    REQUIRE(res.has_value);
    REQUIRE(res.value["total"].as<int64_t>() == 30);
    REQUIRE(res.value["cur"].as<std::string>() == "USD");
  }

  SECTION("state persists across evals in the same session") {
    (void)session->eval("globalThis.__STATE__ = { count: 1 };");
    JsEvalResult res = session->eval("globalThis.__STATE__.count + 4");
    REQUIRE(res.has_value);
    REQUIRE(res.value.as<int64_t>() == 5);
  }
}

TEST_CASE("QuickJsSession: strict sandbox and resource limits", "[quickjs]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div></div>"));

  SECTION("no std, os, or require I/O globals") {
    auto session = make_js_session(doc.getNativeDoc());
    JsEvalResult res = session->eval(
        "({ hasStd: typeof std !== 'undefined', hasOs: typeof os !== 'undefined', hasReq: typeof require !== 'undefined' })");
    REQUIRE(res.has_value);
    REQUIRE_FALSE(res.value["hasStd"].as<bool>());
    REQUIRE_FALSE(res.value["hasOs"].as<bool>());
    REQUIRE_FALSE(res.value["hasReq"].as<bool>());
  }

  SECTION("infinite loop triggers timeout interrupt") {
    JsConfig cfg;
    cfg.limits.timeout_ms = 50;
    auto session = make_js_session(doc.getNativeDoc(), cfg);
    REQUIRE_THROWS_AS(session->eval("while (true) {}"), std::runtime_error);
  }

  SECTION("memory limit prevents unbounded allocation") {
    JsConfig cfg;
    cfg.limits.memory_limit_bytes = 2ULL * 1024ULL * 1024ULL; // 2 MiB
    auto session = make_js_session(doc.getNativeDoc(), cfg);
    REQUIRE_THROWS_AS(
        session->eval("const a = []; for (let i = 0; i < 1000000; i++) a.push('x'.repeat(1024));"),
        std::runtime_error);
  }
}

TEST_CASE("QuickJsSession: DOM read and query bindings", "[quickjs]") {
  Document doc;
  REQUIRE(doc.parseMemory(R"(
    <html>
      <head><title>Test Page</title></head>
      <body>
        <div id="app" class="main wrap" data-role="root">
          <h1 id="title">Hello <span>World</span></h1>
          <ul class="items">
            <li data-id="1">One</li>
            <li data-id="2">Two</li>
          </ul>
        </div>
      </body>
    </html>
  )"));

  auto session = make_js_session(doc.getNativeDoc());
  auto app = doc.FindFirst("#app");
  REQUIRE(app.has_value());

  JsEvalBindings bindings;
  bindings.node = app->getRaw();

  JsEvalResult res = session->eval(R"(({
    tag: node.tagName,
    id: node.id,
    cls: node.className,
    role: node.getAttribute('data-role'),
    hasRole: node.hasAttribute('data-role'),
    matchesApp: node.matches('#app.main'),
    titleText: document.getElementById('title').textContent.trim(),
    ownH1: document.querySelector('h1').innerText.trim(),
    liCount: node.querySelectorAll('li').length,
    xpathFirst: node.xpath('.//li/@data-id').length > 0 ? node.querySelector('li').getAttribute('data-id') : null,
    childrenCount: node.children.length,
    firstTag: node.firstElementChild.tagName,
    lastTag: node.lastElementChild.tagName,
    nextFromH1: document.querySelector('h1').nextElementSibling.tagName,
    prevFromUl: document.querySelector('ul').previousElementSibling.tagName,
    closestDiv: document.querySelector('li').closest('#app').id,
    docTitle: document.title,
    bodyTag: document.body.tagName
  }))",
                                   bindings);

  REQUIRE(res.has_value);
  REQUIRE(res.value["tag"].as<std::string>() == "DIV");
  REQUIRE(res.value["id"].as<std::string>() == "app");
  REQUIRE(res.value["cls"].as<std::string>() == "main wrap");
  REQUIRE(res.value["role"].as<std::string>() == "root");
  REQUIRE(res.value["hasRole"].as<bool>() == true);
  REQUIRE(res.value["matchesApp"].as<bool>() == true);
  REQUIRE(res.value["titleText"].as<std::string>() == "Hello World");
  REQUIRE(res.value["ownH1"].as<std::string>() == "Hello");
  REQUIRE(res.value["liCount"].as<int64_t>() == 2);
  REQUIRE(res.value["xpathFirst"].as<std::string>() == "1");
  REQUIRE(res.value["childrenCount"].as<int64_t>() == 2);
  REQUIRE(res.value["firstTag"].as<std::string>() == "H1");
  REQUIRE(res.value["lastTag"].as<std::string>() == "UL");
  REQUIRE(res.value["nextFromH1"].as<std::string>() == "UL");
  REQUIRE(res.value["prevFromUl"].as<std::string>() == "H1");
  REQUIRE(res.value["closestDiv"].as<std::string>() == "app");
  REQUIRE(res.value["docTitle"].as<std::string>() == "Test Page");
  REQUIRE(res.value["bodyTag"].as<std::string>() == "BODY");
}

TEST_CASE("QuickJsSession: DOM mutation bindings update live tree",
          "[quickjs]") {
  Document doc;
  REQUIRE(doc.parseMemory("<div id='root'><p id='old'>bye</p></div>"));
  auto session = make_js_session(doc.getNativeDoc());

  (void)session->eval(R"(
    const root = document.getElementById('root');
    root.setAttribute('data-hydrated', 'true');
    const old = document.getElementById('old');
    old.remove();

    const span = document.createElement('span');
    span.className = 'badge';
    span.textContent = 'Live';
    root.appendChild(span);

    const box = document.createElement('div');
    box.innerHTML = '<b>A</b><i>B</i>';
    root.appendChild(box);
  )");

  REQUIRE(session->dom_mutation_count() > 0);
  REQUIRE_FALSE(doc.FindFirst("#old").has_value());
  auto root = doc.FindFirst("#root[data-hydrated='true']");
  REQUIRE(root.has_value());
  auto badge = doc.FindFirst("#root span.badge");
  REQUIRE(badge.has_value());
  REQUIRE(badge->Text() == "Live");
  REQUIRE(doc.FindFirst("#root b")->Text() == "A");
  REQUIRE(doc.FindFirst("#root i")->Text() == "B");
}

TEST_CASE("QuickJsSession: pragmatic browser shims and event flushing",
          "[quickjs]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><div id='out'></div></body></html>"));
  JsConfig cfg;
  cfg.url = "https://shop.example.com/products/42?ref=home#top";
  auto session = make_js_session(doc.getNativeDoc(), cfg);

  (void)session->eval(R"(
    localStorage.setItem('k', btoa('ok'));
    const u = new URL(window.location.href);
    window.__META__ = {
      host: location.hostname,
      path: location.pathname,
      ref: u.searchParams.get('ref'),
      stored: atob(localStorage.getItem('k')),
      hasNav: typeof navigator.userAgent === 'string',
      mm: matchMedia('(min-width: 600px)').matches
    };
    document.addEventListener('DOMContentLoaded', () => {
      document.getElementById('out').textContent = 'ready';
    });
    setTimeout(() => {
      window.__META__.timerRan = true;
    }, 0);
    queueMicrotask(() => {
      window.__META__.microRan = true;
    });
  )");

  session->flush_events();
  JsEvalResult res = session->eval("window.__META__");
  REQUIRE(res.has_value);
  REQUIRE(res.value["host"].as<std::string>() == "shop.example.com");
  REQUIRE(res.value["path"].as<std::string>() == "/products/42");
  REQUIRE(res.value["ref"].as<std::string>() == "home");
  REQUIRE(res.value["stored"].as<std::string>() == "ok");
  REQUIRE(res.value["hasNav"].as<bool>() == true);
  REQUIRE(res.value["mm"].as<bool>() == false);
  REQUIRE(res.value["timerRan"].as<bool>() == true);
  REQUIRE(res.value["microRan"].as<bool>() == true);
  REQUIRE(doc.FindFirst("#out")->Text() == "ready");
}

TEST_CASE("QuickJsSession security: sparse array DoS, deep json_to_js, malformed URL, tamper-proof hooks, mock timeout",
          "[js][quickjs][security]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><div id='x'>hi</div></body></html>"));

  SECTION("malformed percent-encoding in JsConfig::url does not crash init") {
    JsConfig cfg;
    cfg.url = "https://example.com/?q=%E0%A4%A&bad=%ZZ";
    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    auto res = sess->eval("location.searchParams.get('q')");
    REQUIRE(res.value.is_string());
  }

  SECTION("sparse array with huge length throws instead of OOM") {
    JsConfig cfg;
    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    REQUIRE_THROWS(sess->eval("const a = []; a.length = 0xFFFFFFFF; a;"));
  }

  SECTION("deeply nested json_to_js dict throws instead of stack overflow") {
    JsConfig cfg;
    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    jsoncons::json deep = 1;
    for (int i = 0; i < 100; ++i) {
      jsoncons::json obj = jsoncons::json::object();
      obj["k"] = std::move(deep);
      deep = std::move(obj);
    }
    JsEvalBindings b;
    b.dict = &deep;
    REQUIRE_THROWS(sess->eval("dict", b));
  }

  SECTION("internal __xsel_* hooks are non-writable") {
    JsConfig cfg;
    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    auto res = sess->eval(
        "globalThis.__xsel_flush_events = 123;"
        "globalThis.__xsel_add_fetch_mock = 123;"
        "typeof globalThis.__xsel_flush_events === 'function' && "
        "typeof globalThis.__xsel_add_fetch_mock === 'function'");
    REQUIRE(res.value.as<bool>() == true);
  }

  SECTION("apply_mock respects timeout_ms") {
    JsConfig cfg;
    cfg.limits.timeout_ms = 50;
    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    scraper::js::MockFnSpec spec{"window.spin", "(() => { while (true) {} })()"};
    REQUIRE_THROWS(sess->apply_mock(spec));
  }
}

TEST_CASE("QuickJsSession UAF prevention and Proxy unwrapping",
          "[js][quickjs][security]") {
  SECTION("removing node invalidates all JS references to it") {
    Document doc;
    REQUIRE(doc.parseMemory("<html><body><div id='x'>hi</div></body></html>"));
    auto sess = make_js_session(doc.getNativeDoc());
    REQUIRE_THROWS_AS(
        sess->eval("const a = document.getElementById('x');"
                   "const b = document.getElementById('x');"
                   "a.remove(); b.tagName;"),
        std::runtime_error);
  }

  SECTION("innerHTML clear invalidates descendant JS references") {
    Document doc;
    REQUIRE(doc.parseMemory(
        "<html><body><div id='p'><span id='c'>hi</span></div></body></html>"));
    auto sess = make_js_session(doc.getNativeDoc());
    REQUIRE_THROWS_AS(
        sess->eval("const c = document.getElementById('c');"
                   "document.getElementById('p').innerHTML = '';"
                   "c.tagName;"),
        std::runtime_error);
  }

  SECTION("removeChild and Document.prototype.querySelector work under trace_missing_access") {
    Document doc;
    REQUIRE(doc.parseMemory(
        "<html><body><div id='p'><span id='c'>hi</span></div></body></html>"));
    JsConfig cfg;
    cfg.debug.trace_missing_access = true;
    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    auto r = sess->eval(
        "const proto = Object.getPrototypeOf(document.__xsel_target__ || document);"
        "const el = proto.querySelector.call(document, '#c');"
        "el ? el.tagName : null");
    REQUIRE(r.value.as_string() == "SPAN");

    REQUIRE_THROWS_AS(
        sess->eval("const p = document.getElementById('p');"
                   "const c1 = document.getElementById('c');"
                   "const c2 = document.getElementById('c');"
                   "p.removeChild(c1); c2.tagName;"),
        std::runtime_error);
  }
}

TEST_CASE("QuickJsSession hardening: invalid Document receiver throws TypeError",
          "[js][quickjs][hardening]") {
  // Arrange
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><div id='a'>1</div></body></html>"));
  auto sess = make_js_session(doc.getNativeDoc());

  // Act & Assert
  REQUIRE_THROWS_AS(
      sess->eval("const p = Object.getPrototypeOf(document);"
                 "p.querySelector.call({}, '#a');"),
      std::runtime_error);
  REQUIRE_THROWS_AS(
      sess->eval("const p = Object.getPrototypeOf(document);"
                 "p.querySelectorAll.call({}, 'div');"),
      std::runtime_error);
  REQUIRE_THROWS_AS(
      sess->eval("const p = Object.getPrototypeOf(document);"
                 "p.getElementById.call({}, 'a');"),
      std::runtime_error);
  REQUIRE_THROWS_AS(
      sess->eval("const p = Object.getPrototypeOf(document);"
                 "p.xpath.call({}, '//div');"),
      std::runtime_error);
}

TEST_CASE("QuickJsSession hardening: failed removeChild preserves wrapper, deep json_to_js/js_to_json safety, shim_state timeout",
          "[js][quickjs][hardening]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><div id='a'><span id='s'>1</span></div><div id='b'></div></body></html>"));
  JsConfig cfg;
  cfg.limits.timeout_ms = 30;
  auto sess = make_js_session(doc.getNativeDoc(), cfg);

  // Failed removeChild (s is not a child of b) must NOT invalidate s's JS wrapper
  auto res = sess->eval(R"(
    const b = document.getElementById('b');
    const s = document.getElementById('s');
    try { b.removeChild(s); } catch (_) {}
    s.textContent;
  )");
  REQUIRE(res.value.as<std::string>() == "1");

  // Throwing getter during js_to_json must not leave a pending exception on ctx
  REQUIRE_THROWS_AS(
      sess->eval("({ get bad() { throw new Error('boom'); } })"),
      std::runtime_error);
  // Subsequent eval must work cleanly with no stale exception
  auto ok = sess->eval("1 + 2");
  REQUIRE(ok.value.as<int>() == 3);

  // shim_state() with an infinite loop in a global's toJSON() must be bounded by timeout, not hang
  (void)sess->eval("window.evilHang = { toJSON() { while(true) {} } };");
  // Must either throw timeout or recover cleanly without hanging
  try {
    (void)sess->shim_state();
  } catch (const std::exception &) {
  }
  auto ok2 = sess->eval("40 + 2");
  REQUIRE(ok2.value.as<int>() == 42);
}
