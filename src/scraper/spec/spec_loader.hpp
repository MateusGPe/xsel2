#pragma once

#include "scraper/dsl/value.hpp"
#include "scraper/scraper.hpp"
#include "scraper/spec/spec_types.hpp"
#include <absl/container/flat_hash_map.h>
#include <jsoncons/json.hpp>
#include <string>
#include <string_view>

namespace scraper::spec {

/// Converts a `jsoncons::json` value into a `dsl::DslValue`.
[[nodiscard]] dsl::DslValue json_to_dsl_value(const jsoncons::json &j,
                                              int depth = 0);

/// Serializes a `dsl::DslArgList` into a compact `jsoncons::json` value.
[[nodiscard]] jsoncons::json dsl_arg_list_to_json(const dsl::DslArgList &args);

/// Converts a `SpecStep` into its canonical JSON representation.
[[nodiscard]] jsoncons::json spec_step_to_json(const SpecStep &step);

/// Converts a `ScraperSpec` into its canonical JSON document.
[[nodiscard]] jsoncons::json spec_to_json(const ScraperSpec &spec);

/// Parses a single scraper JSON object into a `ScraperBuilder`.
[[nodiscard]] ScraperBuilder
parse_scraper_json_node(const jsoncons::json &node,
                        const absl::flat_hash_map<std::string, jsoncons::json>
                            &vars = {});

/// Parses either a single scraper object or a multi-scraper bundle
/// (`{ "version": 1, "vars": {...}, "scrapers": {...} }`).
[[nodiscard]] absl::flat_hash_map<std::string, ScraperBuilder>
parse_scrapers_json_node(const jsoncons::json &doc);

/// Parses a JSON string (single scraper or multi-scraper bundle).
[[nodiscard]] absl::flat_hash_map<std::string, ScraperBuilder>
parse_scrapers_json(std::string_view json_str);

/// Parses a JSON string containing a single scraper definition.
[[nodiscard]] ScraperBuilder parse_scraper_json(std::string_view json_str);

/// Emits a single `Scraper`'s recorded spec as a JSON string.
[[nodiscard]] std::string dump_scraper_json(const Scraper &scraper,
                                            bool pretty = true,
                                            int indent = 2);

/// Emits a map of named scrapers as a JSON bundle string.
[[nodiscard]] std::string dump_scrapers_json(
    const absl::flat_hash_map<std::string, ScraperBuilder> &scrapers,
    bool pretty = true, int indent = 2);

} // namespace scraper::spec
