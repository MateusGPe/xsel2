#include "scraper/js/js_session.hpp"
#include "scraper/scraper.hpp"
#include <catch2/catch_test_macros.hpp>
#include <lxml2-query.h>
#include <string>

using scraper::Scraper;
using scraper::js::JsConfig;
using scraper::js::JsShimConfig;
using scraper::js::json_to_shim_config;
using scraper::js::make_js_session;
using scraper::js::shim_config_to_json;

TEST_CASE("JsShimConfig JSON round-trip preserves all fields", "[js][shims][config]") {
  JsShimConfig cfg;
  cfg.enable_storage = false;
  cfg.enable_crypto = false;
  cfg.user_agent = "CustomAgent/1.0";
  cfg.platform = "macOS";
  cfg.language = "pt-BR";
  cfg.languages = {"pt-BR", "en-US"};
  cfg.screen_width = 1440;
  cfg.screen_height = 900;
  cfg.inner_width = 1280;
  cfg.inner_height = 720;
  cfg.device_pixel_ratio = 2.0;
  cfg.referrer = "https://referrer.example/";
  cfg.initial_cookies = {"sid=abc", "theme=dark"};
  cfg.initial_local_storage = {{"token", "t123"}};
  cfg.initial_session_storage = {{"step", "2"}};
  cfg.max_interval_ticks = 5;

  const auto j = shim_config_to_json(cfg);
  const auto round = json_to_shim_config(j);
  REQUIRE(round.enable_storage == false);
  REQUIRE(round.enable_crypto == false);
  REQUIRE(round.enable_dom_polyfills == true);
  REQUIRE(round.user_agent == "CustomAgent/1.0");
  REQUIRE(round.platform == "macOS");
  REQUIRE(round.language == "pt-BR");
  REQUIRE(round.languages == std::vector<std::string>{"pt-BR", "en-US"});
  REQUIRE(round.screen_width == 1440);
  REQUIRE(round.screen_height == 900);
  REQUIRE(round.inner_width == 1280);
  REQUIRE(round.inner_height == 720);
  REQUIRE(round.device_pixel_ratio == 2.0);
  REQUIRE(round.referrer == "https://referrer.example/");
  REQUIRE(round.initial_cookies == std::vector<std::string>{"sid=abc", "theme=dark"});
  REQUIRE(round.initial_local_storage.at("token") == "t123");
  REQUIRE(round.initial_session_storage.at("step") == "2");
  REQUIRE(round.max_interval_ticks == 5);
}

TEST_CASE("Shims: URL relative resolution and URLSearchParams", "[js][shims][url]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body></body></html>"));
  JsConfig cfg;
  cfg.url = "https://example.com/a/b/page.html?z=2&a=1";
  auto sess = make_js_session(doc.getNativeDoc(), cfg);

  auto res = sess->eval(R"(
    const u1 = new URL('./sub?x=1#top', location.href);
    const u2 = new URL('../root.js', location.href);
    const u3 = new URL('//cdn.example.com/lib.js', location.href);
    u1.hash = '#next';
    const sp = new URLSearchParams('b=2&a=1&b=3');
    sp.sort();
    const keys = [];
    sp.forEach((v, k) => keys.push(k + '=' + v));
    ({
      u1: u1.href,
      u2: u2.href,
      u3: u3.href,
      spSize: sp.size,
      spSorted: keys.join('&'),
      entriesCount: Array.from(sp.entries()).length
    });
  )");
  REQUIRE(res.value["u1"].as<std::string>() == "https://example.com/a/b/sub?x=1#next");
  REQUIRE(res.value["u2"].as<std::string>() == "https://example.com/a/root.js");
  REQUIRE(res.value["u3"].as<std::string>() == "https://cdn.example.com/lib.js");
  REQUIRE(res.value["spSize"].as<int>() == 3);
  REQUIRE(res.value["spSorted"].as<std::string>() == "a=1&b=2&b=3");
  REQUIRE(res.value["entriesCount"].as<int>() == 3);
}

TEST_CASE("Shims: TextEncoder, TextDecoder, and crypto", "[js][shims][encoding]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body></body></html>"));
  auto sess = make_js_session(doc.getNativeDoc(), JsConfig{});

  auto res = sess->eval(R"(
    const enc = new TextEncoder();
    const dec = new TextDecoder();
    const bytes = enc.encode('Olá 🚀');
    const roundtrip = dec.decode(bytes);
    const arr = new Uint8Array(8);
    crypto.getRandomValues(arr);
    const uuid = crypto.randomUUID();
    ({
      isU8: bytes instanceof Uint8Array,
      byteLen: bytes.length,
      roundtrip,
      nonZero: arr.some(b => b !== 0),
      uuidOk: /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(uuid)
    });
  )");
  REQUIRE(res.value["isU8"].as<bool>() == true);
  REQUIRE(res.value["byteLen"].as<int>() == 9);
  REQUIRE(res.value["roundtrip"].as<std::string>() == "Olá 🚀");
  REQUIRE(res.value["nonZero"].as<bool>() == true);
  REQUIRE(res.value["uuidOk"].as<bool>() == true);
}

TEST_CASE("Shims: BOM defaults and JsShimConfig customization", "[js][shims][bom]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body></body></html>"));

  SECTION("desktop defaults out of the box") {
    JsConfig cfg;
    cfg.url = "https://news.example.com/article";
    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    auto res = sess->eval(R"(
      performance.mark('start');
      history.pushState({ p: 1 }, '', '/article/2');
      ({
        sw: screen.width,
        sh: screen.height,
        iw: window.innerWidth,
        ih: window.innerHeight,
        dpr: window.devicePixelRatio,
        histLen: history.length,
        histState: history.state.p,
        perfNow: typeof performance.now() === 'number',
        marks: performance.getEntriesByType('mark').length,
        beacon: navigator.sendBeacon('/log', 'ok'),
        cleanGlobals: !('__XSEL_SHIM_CONFIG__' in globalThis) && !('__XSEL_URL__' in globalThis)
      });
    )");
    REQUIRE(res.value["sw"].as<int>() == 1920);
    REQUIRE(res.value["sh"].as<int>() == 1080);
    REQUIRE(res.value["iw"].as<int>() == 1920);
    REQUIRE(res.value["ih"].as<int>() == 1080);
    REQUIRE(res.value["dpr"].as<double>() == 1.0);
    REQUIRE(res.value["histLen"].as<int>() == 2);
    REQUIRE(res.value["histState"].as<int>() == 1);
    REQUIRE(res.value["perfNow"].as<bool>() == true);
    REQUIRE(res.value["marks"].as<int>() == 1);
    REQUIRE(res.value["beacon"].as<bool>() == true);
    REQUIRE(res.value["cleanGlobals"].as<bool>() == true);
  }

  SECTION("custom JsShimConfig overrides and toggles") {
    JsConfig cfg;
    cfg.url = "https://m.example.com/";
    cfg.shims.user_agent = "MobileBot/2.0";
    cfg.shims.screen_width = 390;
    cfg.shims.screen_height = 844;
    cfg.shims.inner_width = 390;
    cfg.shims.inner_height = 844;
    cfg.shims.device_pixel_ratio = 3.0;
    cfg.shims.referrer = "https://search.example/";
    cfg.shims.initial_cookies = {"ab=1"};
    cfg.shims.initial_local_storage = {{"lang", "pt"}};
    cfg.shims.enable_crypto = false;
    cfg.shims.custom_init_js = "window.__CUSTOM_BOOT__ = 42;";

    auto sess = make_js_session(doc.getNativeDoc(), cfg);
    auto res = sess->eval(R"(
      ({
        ua: navigator.userAgent,
        sw: screen.width,
        dpr: window.devicePixelRatio,
        ref: document.referrer,
        cookie: document.cookie,
        ls: localStorage.getItem('lang'),
        hasCrypto: typeof window.crypto !== 'undefined',
        boot: window.__CUSTOM_BOOT__
      });
    )");
    REQUIRE(res.value["ua"].as<std::string>() == "MobileBot/2.0");
    REQUIRE(res.value["sw"].as<int>() == 390);
    REQUIRE(res.value["dpr"].as<double>() == 3.0);
    REQUIRE(res.value["ref"].as<std::string>() == "https://search.example/");
    REQUIRE(res.value["cookie"].as<std::string>() == "ab=1");
    REQUIRE(res.value["ls"].as<std::string>() == "pt");
    REQUIRE(res.value["hasCrypto"].as<bool>() == false);
    REQUIRE(res.value["boot"].as<int>() == 42);
  }
}

TEST_CASE("Shims: real-HTML DOM polyfills and cookie jar", "[js][shims][dom]") {
  Document doc;
  REQUIRE(doc.parseMemory(R"(
    <html>
      <head><script>1</script></head>
      <body>
        <div id="app" class="box primary" data-user-id="99">
          <span class="item">A</span>
          <span class="item active">B</span>
        </div>
        <input name="email" value="a@b.com">
        <a href="/home">Home</a>
        <img src="/logo.png">
        <form id="f"></form>
      </body>
    </html>
  )"));

  JsConfig cfg;
  cfg.url = "https://app.example.com/dash";
  auto sess = make_js_session(doc.getNativeDoc(), cfg);

  auto res = sess->eval(R"(
    document.cookie = 'a=1; path=/';
    document.cookie = 'b=2; Secure';
    document.cookie = 'a=0; max-age=0';

    const app = document.getElementById('app');
    app.classList.add('hydrated');
    app.classList.remove('box');
    app.classList.toggle('toggled');
    app.dataset.roleName = 'admin';
    app.style.display = 'flex';
    app.style.setProperty('background-color', 'red');
    const rect = app.getBoundingClientRect();

    const spans = app.getElementsByTagName('span');
    const items = document.getElementsByClassName('item active');
    const emails = document.getElementsByName('email');

    ({
      cookie: document.cookie,
      domain: document.domain,
      compat: document.compatMode,
      vis: document.visibilityState,
      focused: document.hasFocus(),
      scriptsLen: document.scripts.length,
      linksLen: document.links.length,
      imagesLen: document.images.length,
      formsLen: document.forms.length,
      spansLen: spans.length,
      itemsLen: items.length,
      emailsLen: emails.length,
      hasHydrated: app.classList.contains('hydrated'),
      hasBox: app.classList.contains('box'),
      hasToggled: app.classList.contains('toggled'),
      dataUserId: app.dataset.userId,
      dataRoleAttr: app.getAttribute('data-role-name'),
      styleDisplay: app.style.display,
      styleBg: app.style.getPropertyValue('background-color'),
      rectWidth: rect.width,
      containsSpan: app.contains(spans[0])
    });
  )");

  REQUIRE(res.value["cookie"].as<std::string>() == "b=2");
  REQUIRE(res.value["domain"].as<std::string>() == "app.example.com");
  REQUIRE(res.value["compat"].as<std::string>() == "CSS1Compat");
  REQUIRE(res.value["vis"].as<std::string>() == "visible");
  REQUIRE(res.value["focused"].as<bool>() == true);
  REQUIRE(res.value["scriptsLen"].as<int>() == 1);
  REQUIRE(res.value["linksLen"].as<int>() == 1);
  REQUIRE(res.value["imagesLen"].as<int>() == 1);
  REQUIRE(res.value["formsLen"].as<int>() == 1);
  REQUIRE(res.value["spansLen"].as<int>() == 2);
  REQUIRE(res.value["itemsLen"].as<int>() == 1);
  REQUIRE(res.value["emailsLen"].as<int>() == 1);
  REQUIRE(res.value["hasHydrated"].as<bool>() == true);
  REQUIRE(res.value["hasBox"].as<bool>() == false);
  REQUIRE(res.value["hasToggled"].as<bool>() == true);
  REQUIRE(res.value["dataUserId"].as<std::string>() == "99");
  REQUIRE(res.value["dataRoleAttr"].as<std::string>() == "admin");
  REQUIRE(res.value["styleDisplay"].as<std::string>() == "flex");
  REQUIRE(res.value["styleBg"].as<std::string>() == "red");
  REQUIRE(res.value["rectWidth"].as<int>() == 0);
  REQUIRE(res.value["containsSpan"].as<bool>() == true);
}

TEST_CASE("Shims: Event, CustomEvent, delay-ordered timers, bounded setInterval, error isolation",
          "[js][shims][events]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><button id='btn'>Go</button></body></html>"));
  JsConfig cfg;
  cfg.shims.max_interval_ticks = 2;
  auto sess = make_js_session(doc.getNativeDoc(), cfg);

  (void)sess->eval(R"(
    window.__ORDER__ = [];
    window.__CUSTOM__ = null;
    window.__INTERVAL_COUNT__ = 0;

    const btn = document.getElementById('btn');
    btn.addEventListener('ping', (e) => {
      window.__CUSTOM__ = e.detail.msg;
    });
    btn.dispatchEvent(new CustomEvent('ping', { detail: { msg: 'pong' } }));

    document.addEventListener('DOMContentLoaded', () => {
      throw new Error('broken analytics script');
    });
    document.addEventListener('DOMContentLoaded', () => {
      window.__ORDER__.push('dcl-ok');
    });

    setTimeout((a, b) => window.__ORDER__.push('t50:' + a + b), 50, 'x', 'y');
    setTimeout(() => window.__ORDER__.push('t10'), 10);
    setTimeout(() => { throw new Error('broken timer'); }, 5);

    const iv = setInterval(() => {
      window.__INTERVAL_COUNT__++;
    }, 10);
  )");

  sess->flush_events();

  auto res = sess->eval("({ custom: window.__CUSTOM__, order: window.__ORDER__, iv: window.__INTERVAL_COUNT__ })");
  REQUIRE(res.value["custom"].as<std::string>() == "pong");
  REQUIRE(res.value["iv"].as<int>() == 2);
  const auto &order = res.value["order"];
  REQUIRE(order.size() == 3);
  REQUIRE(order[0].as<std::string>() == "dcl-ok");
  REQUIRE(order[1].as<std::string>() == "t10");
  REQUIRE(order[2].as<std::string>() == "t50:xy");
}

TEST_CASE("Shims: Headers, AbortController, and fetch AbortSignal", "[js][shims][fetch]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body></body></html>"));
  auto sess = make_js_session(doc.getNativeDoc(), JsConfig{});
  sess->mock_fetch("/api/data", 200, "{\"ok\":true}",
                   jsoncons::json::parse("{\"Content-Type\":\"application/json\"}"));

  (void)sess->eval(R"(
    const h = new Headers({ 'X-Test': 'yes' });
    const ac = new AbortController();
    ac.abort('cancelled');
    window.__FETCH_RES__ = {};
    fetch('/api/data')
      .then(r => r.clone().json())
      .then(d => { window.__FETCH_RES__.ok = d.ok; });
    fetch('/api/data', { signal: ac.signal })
      .catch(e => { window.__FETCH_RES__.aborted = e.name; });
    window.__FETCH_RES__.hdr = h.get('x-test');
  )");
  sess->flush_events();

  auto res = sess->eval("window.__FETCH_RES__");
  REQUIRE(res.value["hdr"].as<std::string>() == "yes");
  REQUIRE(res.value["ok"].as<bool>() == true);
  REQUIRE(res.value["aborted"].as<std::string>() == "AbortError");
}

TEST_CASE("ExecScriptsStep sets document.currentScript during script execution", "[js][shims][dom]") {
  const std::string html = R"(
    <html><body>
      <script id="s1" data-token="abc">
        window.__SEEN_ID__ = document.currentScript ? document.currentScript.id : null;
        window.__SEEN_TOK__ = document.currentScript ? document.currentScript.getAttribute('data-token') : null;
      </script>
    </body></html>
  )";

  scraper::ScraperBuilder s;
  s.Select("html")
      .ExecScripts("script")
      .EvalJs("({ id: window.__SEEN_ID__, tok: window.__SEEN_TOK__, after: document.currentScript })",
              "out");

  auto result = s.scrape_from_string(html);
  REQUIRE(result["out"]["id"].as<std::string>() == "s1");
  REQUIRE(result["out"]["tok"].as<std::string>() == "abc");
  REQUIRE(result["out"]["after"].is_null());
}

TEST_CASE("Shims hardening: IPv6 URL, encodeInto count, el.style sync, dataset keys, DocumentFragment",
          "[js][shims][hardening]") {
  Document doc;
  REQUIRE(doc.parseMemory("<html><body><div id='d'></div></body></html>"));
  auto sess = make_js_session(doc.getNativeDoc());

  auto res = sess->eval(R"(
    const u = new URL('http://[::1]:8080/path?a=1');
    const enc = new TextEncoder();
    const buf = new Uint8Array(3);
    const er = enc.encodeInto('abcd', buf);
    const bi = new BigUint64Array(2);
    crypto.getRandomValues(bi);
    const d = document.getElementById('d');
    d.style.color = 'red';
    d.dataset.fooBar = '42';
    const frag = document.createDocumentFragment();
    const s = document.createElement('span');
    s.textContent = 'ok';
    frag.appendChild(s);
    d.appendChild(frag);
    ({
      hostname: u.hostname,
      port: u.port,
      enc_read: er.read,
      enc_written: er.written,
      bi_type: typeof bi[0],
      style_attr: d.getAttribute('style'),
      dataset_keys: Object.keys(d.dataset),
      frag_html: d.innerHTML
    });
  )");

  CHECK(res.value["hostname"].as<std::string>() == "[::1]");
  CHECK(res.value["port"].as<std::string>() == "8080");
  CHECK(res.value["enc_read"].as<int>() == 3);
  CHECK(res.value["enc_written"].as<int>() == 3);
  CHECK(res.value["bi_type"].as<std::string>() == "bigint");
  CHECK(res.value["style_attr"].as<std::string>().find("color") != std::string::npos);
  REQUIRE(res.value["dataset_keys"].is_array());
  CHECK(res.value["dataset_keys"].size() == 1);
  CHECK(res.value["frag_html"].as<std::string>() == "<span>ok</span>");
}
