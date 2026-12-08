#include <catch2/catch_test_macros.hpp>
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include <string>

TEST_CASE("ExecScriptsStep: mutates DOM and populates window.__STATE__",
          "[quickjs][steps]") {
  const std::string html = R"(
    <html>
      <body>
        <div id="mount"></div>
        <script type="application/ld+json">{"@type": "Product"}</script>
        <script src="https://cdn.example.com/app.js"></script>
        <script>
          window.__STATE__ = (() => ({ sku: "MK-75", price: 199.5 }))();
          document.addEventListener("DOMContentLoaded", () => {
            const el = document.createElement("h1");
            el.className = "hydrated-title";
            el.textContent = "Mechanical Keyboard";
            document.getElementById("mount").appendChild(el);
          });
        </script>
      </body>
    </html>
  )";

  scraper::ScraperBuilder s;
  s.ExecScripts("script")
      .Find("h1.hydrated-title")
      .Set("title")
      .EvalJs("window.__STATE__", "state");

  auto out = s.scrape_from_string(html);
  REQUIRE(out["title"].as<std::string>() == "Mechanical Keyboard");
  REQUIRE(out["state"]["sku"].as<std::string>() == "MK-75");
  REQUIRE(out["state"]["price"].as<double>() == 199.5);
  REQUIRE(s.metrics().js_scripts_executed == 1);
  REQUIRE(s.metrics().js_eval_attempts == 1);
  REQUIRE(s.metrics().js_dom_mutations > 0);
}

TEST_CASE("EvalJsStep: reads node, values, dict and updates dict or values",
          "[quickjs][steps]") {
  const std::string html = R"(
    <article data-id="A-99">
      <span class="p">10</span>
      <span class="p">25</span>
    </article>
  )";

  scraper::ScraperBuilder s;
  s.Select("article")
      .FindAll("span.p")
      .EvalJs("values.reduce((acc, x) => acc + Number(x), 0)", "sum")
      .EvalJs("node.getAttribute('data-id') + ':' + dict.sum", "tag");

  auto out = s.scrape_from_string(html);
  REQUIRE(out["sum"].as<int64_t>() == 35);
  REQUIRE(out["tag"].as<std::string>() == "A-99:35");
}

TEST_CASE("ExecScriptsStep & EvalJsStep: ErrorPolicy and ignore_errors",
          "[quickjs][steps]") {
  const std::string html = "<html><body><script>throw new Error('boom');</script></body></html>";

  SECTION("ignore_errors=true skips script errors") {
    scraper::ScraperBuilder s;
    s.ExecScripts("script", /*ignore_errors=*/true)
        .EvalJs("1 + 2", "ok");
    auto out = s.scrape_from_string(html);
    REQUIRE(out["ok"].as<int64_t>() == 3);
    REQUIRE(s.metrics().js_eval_errors == 1);
  }

  SECTION("ThrowOnError rethrows JS exception") {
    scraper::ScraperBuilder s;
    s.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    s.ExecScripts("script", /*ignore_errors=*/false);
    REQUIRE_THROWS(s.scrape_from_string(html));
  }
}

TEST_CASE("DSL: exec_scripts and eval_js steps", "[quickjs][dsl]") {
  const std::string html = R"(
    <html><body>
      <div id="app"></div>
      <script>
        window.__DATA__ = { name: "Xsel", ver: 2 };
        const p = document.createElement("p");
        p.className = "gen";
        p.textContent = "Generated";
        document.getElementById("app").appendChild(p);
      </script>
    </body></html>
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(R"(
    s = Scraper()
      | exec_scripts("script")
      | find("p.gen") -> "gen"
      | eval_js("window.__DATA__", "data")
  )");
  auto out = scrapers.at("s").scrape_from_string(html);
  REQUIRE(out["gen"].as<std::string>() == "Generated");
  REQUIRE(out["data"]["name"].as<std::string>() == "Xsel");
  REQUIRE(out["data"]["ver"].as<int64_t>() == 2);
}

TEST_CASE("Scraper & DSL: js_mock, js_spy, and js_debug", "[quickjs][dsl]") {
  const std::string html = R"(
    <html><body>
      <div id="app">init</div>
      <script>
        window.track = (ev) => "tracked:" + ev;
      </script>
      <script>
        const u = navigator.userAgent;
        const r = window.track("click");
        document.getElementById("app").setAttribute("data-ua", u);
        console.log("done", r);
        const missing = window.chrome;
      </script>
    </body></html>
  )";

  SECTION("Scraper C++ API configures debug, mocks, spies, and captures report") {
    scraper::ScraperBuilder s;
    s.set_js_debug(scraper::js::JsDebugConfig::all());
    s.js_mock_value("navigator.userAgent", "XselTestBot/2.0");
    s.ExecScripts("script")
        .EvalJs("document.getElementById('app').getAttribute('data-ua')", "ua");

    auto out = s.scrape_from_string(html);
    REQUIRE(out["ua"].as<std::string>() == "XselTestBot/2.0");
    auto rep = s.js_debug_report();
    REQUIRE(rep.mutations.size() == 1);
    REQUIRE(rep.console_logs.size() == 1);
    REQUIRE_FALSE(rep.missing_accesses.empty());
  }

  SECTION("DSL js_mock, js_spy, and js_debug steps") {
    scraper::dsl::DslParser parser;
    auto scrapers = parser.parse(R"DSL(
      s = Scraper()
        | js_mock("navigator.userAgent", "DslBot/1.0")
        | exec_scripts("script")
        | js_spy("window.track")
        | eval_js("window.track('dsl')", "tracked")
        | js_debug("debug_report")
    )DSL");
    auto out = scrapers.at("s").scrape_from_string(html);
    REQUIRE(out["tracked"].as<std::string>() == "tracked:dsl");
    REQUIRE(out["debug_report"]["calls"].size() == 1);
    REQUIRE(out["debug_report"]["calls"][0]["path"].as<std::string>() ==
            "window.track");
  }

  SECTION("Scraper js_shim_state() and DSL js_shim_state() recover shim data") {
    const char *shim_html = R"(
      <html><body><script>
        localStorage.setItem("token", "tok123");
        document.cookie = "user=alice";
        window.myResult = { count: 7 };
      </script></body></html>
    )";
    scraper::ScraperBuilder s;
    s.set_js_debug(scraper::js::JsDebugConfig::detect_mocks());
    s.ExecScripts("script").JsShimState("shim_state");
    auto out = s.scrape_from_string(shim_html);
    REQUIRE(out["shim_state"]["local_storage"]["token"].as<std::string>() == "tok123");
    REQUIRE(out["shim_state"]["cookies"]["user"].as<std::string>() == "alice");
    REQUIRE(out["shim_state"]["window_globals"]["myResult"]["count"].as<int>() == 7);
    REQUIRE(s.js_shim_state().local_storage.at("token") == "tok123");

    scraper::dsl::DslParser parser;
    auto scrapers = parser.parse(R"DSL(
      s = Scraper()
        | exec_scripts("script")
        | js_shim_state("state")
    )DSL");
    auto dsl_out = scrapers.at("s").scrape_from_string(shim_html);
    REQUIRE(dsl_out["state"]["local_storage"]["token"].as<std::string>() == "tok123");
  }
}
