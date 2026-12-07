#include "scraper/dsl/step_registry.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string>
#include <vector>

namespace {

struct RecordedParseEvent {
  std::string kind;
  std::string name;
  int line = 0;
  int col = 0;
};

class TestParseObserver final : public scraper::dsl::DslParseObserver {
public:
  std::vector<RecordedParseEvent> events;

  void on_extractor_added(const std::shared_ptr<scraper::Extractor> &ext,
                          int line, int col) override {
    events.push_back({"extractor", ext ? ext->name() : "", line, col});
  }

  void on_step_added(const std::shared_ptr<scraper::Step> &,
                     std::string_view name, int line, int col) override {
    events.push_back({"step", std::string(name), line, col});
  }
};

class StubTagStep final : public scraper::Step {
public:
  explicit StubTagStep(std::string tag) : tag_(std::move(tag)) {}

  void apply(Node, std::vector<std::string> &values,
             jsoncons::json &) override {
    for (auto &v : values) {
      v += ":" + tag_;
    }
  }

private:
  std::string tag_;
};

} // namespace

TEST_CASE("Extractor and nested step introspection accessors work",
          "[debug_hooks]") {
  scraper::ScraperBuilder builder;
  builder.Select("div.item", "items")
      .Text()
      .Tee({std::make_shared<scraper::TrimStep>()})
      .WhenExists(".badge", {std::make_shared<scraper::LowerStep>()})
      .Each(".tag", "tags", {std::make_shared<scraper::TextStep>()});

  const auto &exts = builder.get_extractors();
  REQUIRE(exts.size() == 1);
  REQUIRE(exts[0]->name() == "items");
  REQUIRE(exts[0]->selector() != nullptr);
  REQUIRE(exts[0]->steps().size() == 4);

  auto tee = std::dynamic_pointer_cast<scraper::TeeStep>(exts[0]->steps()[1]);
  REQUIRE(tee != nullptr);
  REQUIRE(tee->steps().size() == 1);
  tee->set_steps({std::make_shared<StubTagStep>("tee")});
  REQUIRE(tee->steps().size() == 1);

  auto cond =
      std::dynamic_pointer_cast<scraper::ConditionalStep>(exts[0]->steps()[2]);
  REQUIRE(cond != nullptr);
  REQUIRE(cond->steps().size() == 1);
  cond->set_steps({std::make_shared<StubTagStep>("cond")});
  REQUIRE(cond->steps().size() == 1);

  auto sub =
      std::dynamic_pointer_cast<scraper::SubExtractStep>(exts[0]->steps()[3]);
  REQUIRE(sub != nullptr);
  REQUIRE(sub->extractor() != nullptr);
  REQUIRE(sub->extractor()->name() == "tags");

  std::vector<std::shared_ptr<scraper::Step>> replacement;
  replacement.push_back(exts[0]->steps()[0]);
  replacement.push_back(std::make_shared<StubTagStep>("wrapped"));
  exts[0]->set_steps(std::move(replacement));
  REQUIRE(exts[0]->steps().size() == 2);
}

TEST_CASE("DslParser observer reports extractor and step source locations",
          "[debug_hooks]") {
  const std::string dsl = R"(
s = Scraper()
  | $("h1") {
      text
      | trim
      -> "title"
    }
)";

  TestParseObserver obs;
  scraper::dsl::DslParser parser;
  parser.set_observer(&obs);
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("s"));
  REQUIRE(obs.events.size() >= 4);

  bool saw_extractor = false;
  bool saw_trim = false;
  for (const auto &ev : obs.events) {
    if (ev.kind == "extractor") {
      saw_extractor = true;
      REQUIRE(ev.line == 3);
    } else if (ev.kind == "step" && ev.name == "trim") {
      saw_trim = true;
      REQUIRE(ev.line == 5);
    }
  }
  REQUIRE(saw_extractor);
  REQUIRE(saw_trim);
}

TEST_CASE("External DSL step registration and portable debug no-op steps work",
          "[debug_hooks]") {
  scraper::dsl::register_external_dsl_step(
      "test_ext_debug_hook",
      [](scraper::ScraperBuilder &b, const scraper::dsl::DslArgList &,
         std::string_view) { b.Trim(); });

  const std::string dsl = R"(
p = Scraper()
  | $("p") {
      text
      | test_ext_debug_hook()
      | trace("lbl")
      | trace_on()
      | trace_off()
      | inspect_node()
      | dump_slots()
      | snapshot("s1")
      | diff("s1")
      | breakpoint("bp1")
      | assert_not_empty("missing")
      | assert_match("hello")
      -> "val"
    }
  | finalize {
      assert_key("val")
    }
)";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("p"));
  auto res = scrapers.at("p").scrape_from_string("<p>  hello  </p>");
  REQUIRE(res["val"].as<std::string>() == "hello");
}
