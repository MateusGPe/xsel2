#pragma once

#include "cli/cli_options.hpp"
#include "scraper/metrics.hpp"
#include "scraper/scraper.hpp"
#include <absl/container/flat_hash_map.h>
#include <jsoncons/json.hpp>
#include <string>
#include <string_view>

namespace xsel::cli {

/// Holds either a compiled selector pipeline or parsed DSL scrapers so each
/// worker thread can own an independent copy without sharing mutable state.
struct ScraperTemplate {
  bool use_selector = false;
  scraper::ScraperBuilder selector_builder;
  absl::flat_hash_map<std::string, scraper::ScraperBuilder> dsl_scrapers;
  std::string scraper_name;

  void set_js_url(const std::string &url);
  jsoncons::json run(std::string_view html);
  scraper::ExtractionMetrics collect_metrics() const;
};

ScraperTemplate build_template(const CliOptions &opts);
void emit_metrics_if_requested(const CliOptions &opts,
                               const scraper::ExtractionMetrics &metrics);
void emit_js_debug_if_requested(const CliOptions &opts,
                                const ScraperTemplate &tpl);
int run_batch(const CliOptions &opts, const ScraperTemplate &tpl);
#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
int run_eidos_fit_batch(const CliOptions &opts);
#endif
#ifdef XSEL_USE_WARC
int run_warc(const CliOptions &opts, const ScraperTemplate &tpl);
int run_pack_warc(const CliOptions &opts);
#endif

} // namespace xsel::cli
