#pragma once

#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include <absl/container/flat_hash_map.h>
#include <iostream>
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace xsel::cli {

[[nodiscard]] inline std::string format_json(const jsoncons::json &doc,
                                             bool compact) {
  std::string out;
  if (compact) {
    doc.dump(out);
  } else {
    doc.dump_pretty(out);
  }
  return out;
}

inline void write_json(std::ostream &os, const jsoncons::json &doc,
                       bool compact) {
  os << format_json(doc, compact) << '\n';
}

inline void print_json(const jsoncons::json &doc, bool compact) {
  write_json(std::cout, doc, compact);
}

[[nodiscard]] inline scraper::ScraperBuilder
make_quick_selector_builder(std::string_view selector) {
  scraper::ScraperBuilder builder;
  builder.Select(selector, "matches").Text().Squish().Set("text");
  return builder;
}

[[nodiscard]] inline jsoncons::json run_dsl_scrapers(
    absl::flat_hash_map<std::string, scraper::ScraperBuilder> &scrapers,
    std::string_view scraper_name, std::string_view html) {
  if (scrapers.empty()) {
    throw std::runtime_error("No scrapers found in DSL file.");
  }

  if (!scraper_name.empty()) {
    auto it = scrapers.find(scraper_name);
    if (it == scrapers.end()) {
      throw std::runtime_error("Scraper '" + std::string(scraper_name) +
                               "' not found.");
    }
    return it->second.scrape_from_string(html);
  }

  if (scrapers.size() == 1) {
    return scrapers.begin()->second.scrape_from_string(html);
  }

  Document doc;
  if (!doc.parseMemory(html)) {
    throw std::runtime_error("Failed to parse HTML/XML content.");
  }
  jsoncons::json all = jsoncons::json::object();
  for (auto &[name, builder] : scrapers) {
    jsoncons::json out = jsoncons::json::object();
    builder.scrape_document(doc, out, name);
    all.insert_or_assign(name, std::move(out));
  }
  return all;
}

} // namespace xsel::cli
