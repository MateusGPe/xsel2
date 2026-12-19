#include <catch2/catch_test_macros.hpp>

#include "digger/digger.hpp"
#include "query/json_query.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"

#include <atomic>
#include <string>
#include <thread>
#include <vector>

TEST_CASE("Concurrent Scraper instances scrape independently without races",
          "[multithread][raii]") {
  scraper::dsl::DslParser parser;
  auto builders = parser.parse(R"(
    Main := Scraper()
      .find("h1", Value.Text).trim().set("title")
      .find("li", Value.Text).set("count");
  )");
  REQUIRE(builders.contains("Main"));
  const auto &builder = builders["Main"];

  std::atomic<int> failures{0};
  constexpr int kThreads = 4;
  constexpr int kIters = 15;

  std::vector<std::thread> threads;
  threads.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t]() {
      for (int i = 0; i < kIters; ++i) {
        auto sc = builder;
        auto sc_copy = sc;
        std::string html = "<html><body><h1>Doc " + std::to_string(t) + "-" +
                           std::to_string(i) +
                           "</h1><ul><li>a</li><li>b</li></ul></body></html>";
        auto out = sc_copy.scrape_from_string(html);
        if (!out.contains("title")) {
          failures.fetch_add(1, std::memory_order_relaxed);
        }
      }
    });
  }
  for (auto &th : threads) {
    th.join();
  }
  REQUIRE(failures.load() == 0);
}

TEST_CASE("Concurrent DslParser, digger, and json_query execution",
          "[multithread][raii]") {
  std::atomic<int> ok_count{0};
  constexpr int kThreads = 4;
  constexpr int kIters = 10;

  std::vector<std::thread> threads;
  threads.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&]() {
      for (int i = 0; i < kIters; ++i) {
        scraper::dsl::DslParser p;
        auto bs = p.parse(R"(S := Scraper().find("p", Value.Text).set("v");)");
        auto doc = xsel::query::parse_json(R"({"x":[10,20,30]})");
        auto q = xsel::query::evaluate_jsonpath(doc, "$.x[1]");
        auto d = digger::parse_object(R"({k: 1, s: "ok"})", true);
        if (bs.contains("S") && !q.empty() && d.contains("k")) {
          ok_count.fetch_add(1, std::memory_order_relaxed);
        }
      }
    });
  }
  for (auto &th : threads) {
    th.join();
  }
  REQUIRE(ok_count.load() == kThreads * kIters);
}
