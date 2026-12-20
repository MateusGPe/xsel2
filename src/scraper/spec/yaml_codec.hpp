#pragma once

#include "scraper/scraper.hpp"
#include <absl/container/flat_hash_map.h>
#include <jsoncons/json.hpp>
#include <string>
#include <string_view>

namespace scraper::spec {

/// Returns true when `xsel2` was compiled with `XSEL_USE_YAML=ON`.
[[nodiscard]] bool has_yaml_support() noexcept;

/// Parses YAML 1.2 text into a `jsoncons::json` document.
[[nodiscard]] jsoncons::json yaml_to_json(std::string_view yaml_str);

/// Serializes a `jsoncons::json` document into YAML 1.2 text.
[[nodiscard]] std::string json_to_yaml(const jsoncons::json &doc);

/// Parses a YAML string (single scraper or multi-scraper bundle).
[[nodiscard]] absl::flat_hash_map<std::string, ScraperBuilder>
parse_scrapers_yaml(std::string_view yaml_str);

/// Parses a YAML string containing a single scraper definition.
[[nodiscard]] ScraperBuilder parse_scraper_yaml(std::string_view yaml_str);

/// Emits a single `Scraper`'s recorded spec as a YAML string.
[[nodiscard]] std::string dump_scraper_yaml(const Scraper &scraper);

/// Emits a map of named scrapers as a YAML bundle string.
[[nodiscard]] std::string dump_scrapers_yaml(
    const absl::flat_hash_map<std::string, ScraperBuilder> &scrapers);

/// Loads scrapers from a file, auto-detecting `.dsl`, `.json`, `.yaml`, `.yml`.
[[nodiscard]] absl::flat_hash_map<std::string, ScraperBuilder>
load_scrapers_file(const std::string &filepath);

} // namespace scraper::spec
