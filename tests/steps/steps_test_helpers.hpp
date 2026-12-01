#pragma once

#include "scraper/dsl_parser.hpp"
#include <jsoncons/json.hpp>
#include <lxml2-query.h>
#include <string>

inline Node dummy_node() { return Node(nullptr); }

// Runs a one-step DSL pipeline over `<p>value</p>` and returns the JSON result.
inline jsoncons::json run_pipeline(const std::string &step_dsl,
                                   const std::string &value) {
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse("s = Scraper() | $(\"p\") { text | " + step_dsl +
                               " -> \"out\" };");
  return scrapers.at("s").scrape_from_string("<p>" + value + "</p>");
}
