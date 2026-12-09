#include "xsel_debug/debug_steps.hpp"
#include "xsel_debug/step_trace.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <thread>
#include <vector>

namespace {

class RecordingSink final : public xsel_debug::StepTraceSink {
public:
  std::vector<std::string> entered;
  std::vector<std::string> exited;
  std::vector<std::string> errors;

  void on_enter(const xsel_debug::TraceNode &node) override {
    entered.push_back(node.name);
  }
  void on_exit(const xsel_debug::TraceNode &node) override {
    exited.push_back(node.name);
  }
  void on_error(const xsel_debug::TraceNode &node) override {
    errors.push_back(node.error);
  }
};

class ScriptedHook final : public xsel_debug::StepDebugHook {
public:
  std::vector<std::string> seen_steps;
  xsel_debug::BreakpointAction action_on_match =
      xsel_debug::BreakpointAction::Continue;
  std::string abort_on_step;

  xsel_debug::BreakpointAction
  on_break(const xsel_debug::StepBreakpointView &view) override {
    seen_steps.push_back(view.name);
    if (!abort_on_step.empty() && view.name == abort_on_step) {
      return xsel_debug::BreakpointAction::Abort;
    }
    return action_on_match;
  }
};

} // namespace

TEST_CASE("Shared diff helpers compute list and JSON diffs", "[xsel_debug]") {
  const std::vector<std::string> a = {"one", "two", "three"};
  const std::vector<std::string> b = {"one", "TWO", "three", "four"};
  auto ld = xsel_debug::compute_list_diff(a, b);
  REQUIRE_FALSE(ld.empty());
  REQUIRE(ld.unchanged_count == 2);
  REQUIRE(ld.modified.size() == 1);
  REQUIRE(ld.modified[0].index == 1);
  REQUIRE(ld.modified[0].old_val == "two");
  REQUIRE(ld.modified[0].new_val == "TWO");
  REQUIRE(ld.added.size() == 1);
  REQUIRE(ld.added[0] == "four");
  REQUIRE(ld.removed.empty());

  auto ld_same = xsel_debug::compute_list_diff(a, a);
  REQUIRE(ld_same.empty());

  jsoncons::json j1 = jsoncons::json::parse(R"({"a": 1, "b": "x", "c": [1, 2]})");
  jsoncons::json j2 = jsoncons::json::parse(R"({"a": 2, "c": [1, 2], "d": true})");
  auto jd = xsel_debug::compute_json_diff(j1, j2);
  REQUIRE_FALSE(jd.empty());
  REQUIRE(jd.entries.size() == 3); // a changed, b removed, d set
}

TEST_CASE("ScraperInstrumenter traces nested DSL blocks, guards, and diffs",
          "[xsel_debug]") {
  const std::string dsl = R"(
p = Scraper()
  | $("div.card", "cards") {
      skip_if_exists(".ad")
      | find("h2") | trim
      | tee { lower -> "slug" }
      -> "title"
      | when_exists(".badge") { find(".badge") -> "badge" }
      | each(".tag", "tags") { text }
    }
  | finalize {
      omit_keys(["slug"])
    }
)";

  const std::string html = R"(
    <div>
      <div class="card">
        <h2>  Widget  </h2>
        <span class="badge">NEW</span>
        <span class="tag">t1</span>
      </div>
      <div class="card">
        <span class="ad">Sponsored</span>
        <h2>Ad Item</h2>
      </div>
    </div>
  )";

  xsel_debug::StepDebugSession session;
  xsel_debug::StepDebugConfig cfg;
  cfg.enabled = true;
  session.set_config(cfg);

  auto sink = std::make_shared<RecordingSink>();
  session.set_sink(sink);

  xsel_debug::DslDebugParser dbg_parser;
  auto parsed = dbg_parser.parse(dsl);
  REQUIRE(parsed.scrapers.contains("p"));

  scraper::Scraper &sc = parsed.scrapers.at("p");
  xsel_debug::ScraperInstrumenter::instrument(sc, session, &parsed.loc_map);

  Document doc;
  REQUIRE(doc.parseMemory(html));
  jsoncons::json out = jsoncons::json::object();
  session.run(sc, doc, out);

  REQUIRE(out["cards"].is_object());
  REQUIRE(out["cards"]["title"].as<std::string>() == "Widget");
  REQUIRE(out["cards"]["badge"].as<std::string>() == "NEW");
  REQUIRE_FALSE(out["cards"].contains("slug"));

  const auto &rep = session.report();
  REQUIRE(rep.total_steps > 0);
  REQUIRE(rep.total_extractors == 1);
  REQUIRE(rep.total_skips == 1);
  REQUIRE(rep.total_errors == 0);
  REQUIRE_FALSE(sink->entered.empty());
  REQUIRE(sink->entered.size() == sink->exited.size());

  const jsoncons::json rep_json = rep.to_json();
  REQUIRE(rep_json.contains("root"));
  REQUIRE(rep_json["total_skips"].as<size_t>() == 1);

  const std::string pretty = rep.to_pretty_text();
  REQUIRE(pretty.find("ScraperRun") != std::string::npos);
  REQUIRE(pretty.find("trim") != std::string::npos);
}

TEST_CASE("StepDebugHook supports step_by_step and Abort", "[xsel_debug]") {
  const std::string dsl = R"(
s = Scraper()
  | $("p") { text | trim | lower -> "val" }
)";
  xsel_debug::DslDebugParser dbg_parser;
  auto parsed = dbg_parser.parse(dsl);
  scraper::Scraper &sc = parsed.scrapers.at("s");

  xsel_debug::StepDebugSession session;
  xsel_debug::StepDebugConfig cfg;
  cfg.enabled = true;
  cfg.step_by_step = true;
  session.set_config(cfg);

  auto hook = std::make_shared<ScriptedHook>();
  hook->action_on_match = xsel_debug::BreakpointAction::StepInto;
  hook->abort_on_step = "lower";
  session.set_hook(hook);

  xsel_debug::ScraperInstrumenter::instrument(sc, session, &parsed.loc_map);

  Document doc;
  REQUIRE(doc.parseMemory("<p>  HELLO  </p>"));
  jsoncons::json out = jsoncons::json::object();
  session.run(sc, doc, out);

  REQUIRE(hook->seen_steps.size() >= 3);
  REQUIRE(session.report().total_aborts == 1);
  REQUIRE_FALSE(out.contains("val"));
}

TEST_CASE("StepDebugSession hardening: concurrent registration and max_nodes cap",
          "[xsel_debug][hardening]") {
  // Concurrent register_debug_dsl_steps() across threads must be race-free
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i) {
    threads.emplace_back([] { xsel_debug::register_debug_dsl_steps(); });
  }
  for (auto &t : threads) {
    t.join();
  }

  // max_nodes cap records dropped_nodes without crashing or corrupting stack_
  xsel_debug::StepDebugConfig cfg;
  cfg.max_nodes = 2;
  xsel_debug::StepDebugSession session;
  session.set_config(cfg);
  xsel_debug::DslDebugParser parser;
  auto parsed = parser.parse(R"(s = Scraper() | $("li") { text | trim | lower -> "v" };)");
  auto sb = parsed.scrapers.at("s");
  xsel_debug::ScraperInstrumenter::instrument(sb, session, &parsed.loc_map);
  (void)sb.scrape_from_string("<ul><li> A </li><li> B </li></ul>");
  CHECK(session.report().dropped_nodes > 0);
}
