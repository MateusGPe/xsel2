#include "xsel_debug/debug_steps.hpp"
#include "xsel_debug/step_trace.hpp"
#include "scraper/scraper.hpp"
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

namespace {

class BpHook final : public xsel_debug::StepDebugHook {
public:
  std::vector<std::string> hits;

  xsel_debug::BreakpointAction
  on_break(const xsel_debug::StepBreakpointView &view) override {
    hits.push_back(view.name);
    return xsel_debug::BreakpointAction::Continue;
  }
};

} // namespace

TEST_CASE("Debug DSL steps trace, snapshot/diff, inspect, and dump_slots work",
          "[xsel_debug][debug_steps]") {
  xsel_debug::register_debug_dsl_steps();

  const std::string dsl = R"(
p = Scraper()
  | $("div.item") {
      text | trim
      | save("raw")
      | snapshot("before_lower")
      | lower
      | diff("before_lower", "after_lower")
      | inspect_node("item_node")
      | dump_slots("item_slots")
      | debug("dbg", print_dict=false, print_node=false, print_slots=true, print_loc=true)
      | trace("checkpoint")
      | trace_off()
      | prepend("x-")
      | trace_on()
      -> "val"
    }
)";

  xsel_debug::DslDebugParser dbg_parser;
  auto parsed = dbg_parser.parse(dsl);
  REQUIRE(parsed.scrapers.contains("p"));

  xsel_debug::StepDebugSession session;
  xsel_debug::StepDebugConfig cfg;
  cfg.enabled = true;
  session.set_config(cfg);

  scraper::Scraper &sc = parsed.scrapers.at("p");
  xsel_debug::ScraperInstrumenter::instrument(sc, session, &parsed.loc_map);

  Document doc;
  REQUIRE(doc.parseMemory(R"(<div class="item">  HELLO  </div>)"));
  jsoncons::json out = jsoncons::json::object();
  session.run(sc, doc, out);

  REQUIRE(out["val"].as<std::string>() == "x-hello");
  REQUIRE(session.get_snapshot("before_lower") != nullptr);

  // Verify trace_off suppressed recording prepend("x-")
  const std::string pretty = session.report().to_pretty_text();
  REQUIRE(pretty.find("checkpoint") != std::string::npos);
  REQUIRE(pretty.find("prepend") == std::string::npos);
}

TEST_CASE("breakpoint() condition and assert_* steps behave as expected",
          "[xsel_debug][debug_steps]") {
  xsel_debug::register_debug_dsl_steps();

  const std::string dsl = R"(
ok = Scraper()
  | $("p") {
      text | trim
      | assert_not_empty("must have text")
      | assert_match("^[a-z]+$", "lowercase only")
      | breakpoint("bp_empty", condition="empty")
      | breakpoint("bp_non_empty", condition="non_empty")
      -> "val"
    }
  | finalize {
      assert_key("val", "val missing")
    }
)";

  xsel_debug::DslDebugParser dbg_parser;
  auto parsed = dbg_parser.parse(dsl);
  scraper::Scraper &sc = parsed.scrapers.at("ok");

  xsel_debug::StepDebugSession session;
  xsel_debug::StepDebugConfig cfg;
  cfg.enabled = true;
  session.set_config(cfg);
  auto hook = std::make_shared<BpHook>();
  session.set_hook(hook);

  xsel_debug::ScraperInstrumenter::instrument(sc, session, &parsed.loc_map);

  Document doc;
  REQUIRE(doc.parseMemory("<p>  hello  </p>"));
  jsoncons::json out = jsoncons::json::object();
  session.run(sc, doc, out);

  REQUIRE(out["val"].as<std::string>() == "hello");
  REQUIRE(hook->hits.size() == 1);
  REQUIRE(hook->hits[0] == "bp_non_empty");

  // Failing assertion
  const std::string bad_dsl = R"(
bad = Scraper()
  | $("p") { text | trim | assert_not_empty("empty text!") -> "v" }
)";
  auto bad_parsed = dbg_parser.parse(bad_dsl);
  scraper::Scraper &bad_sc = bad_parsed.scrapers.at("bad");
  bad_sc.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  xsel_debug::StepDebugSession bad_session;
  xsel_debug::ScraperInstrumenter::instrument(bad_sc, bad_session,
                                              &bad_parsed.loc_map);

  Document empty_doc;
  REQUIRE(empty_doc.parseMemory("<p>   </p>"));
  jsoncons::json bad_out = jsoncons::json::object();
  REQUIRE_THROWS(bad_session.run(bad_sc, empty_doc, bad_out));
}
