#pragma once

#include <cstddef>
#include <jsoncons/json.hpp>

namespace scraper {

#define XSEL_METRICS_FIELDS(X)                                                 \
  X(bytes_scanned)                                                             \
  X(js_block_attempts)                                                         \
  X(js_block_hits)                                                             \
  X(js_block_prefix_misses)                                                    \
  X(js_block_unbalanced)                                                       \
  X(js_block_limit_exceeded)                                                   \
  X(parse_js_attempts)                                                         \
  X(parse_js_empty)                                                            \
  X(parse_js_partial)                                                          \
  X(parse_js_depth_overflows)                                                  \
  X(parse_js_limit_exceeded)                                                   \
  X(json_parse_failures)                                                       \
  X(csv_parse_failures)                                                        \
  X(structured_parse_failures)                                                 \
  X(selector_attempts)                                                         \
  X(selector_misses)                                                           \
  X(xpath_attempts)                                                            \
  X(xpath_misses)                                                              \
  X(xpath_errors)                                                              \
  X(dict_key_misses)                                                           \
  X(step_errors)                                                               \
  X(js_eval_attempts)                                                          \
  X(js_eval_errors)                                                            \
  X(js_scripts_executed)                                                       \
  X(js_dom_mutations)                                                          \
  X(eidos_fit_attempts)                                                        \
  X(eidos_fit_failures)                                                        \
  X(eidos_extract_attempts)                                                    \
  X(eidos_distill_attempts)                                                    \
  X(eidos_gate_failures)                                                       \
  X(eidos_container_misses)                                                    \
  X(eidos_simhash_drifts)                                                      \
  X(eidos_slot_fill_failures)                                                  \
  X(eidos_slot_type_drifts)                                                    \
  X(eidos_cardinality_drops)                                                   \
  X(eidos_cache_hits)                                                          \
  X(eidos_cache_misses)                                                        \
  X(eidos_refits)                                                              \
  X(eidos_refit_failures)                                                      \
  X(eidos_model_saves)                                                         \
  X(eidos_model_loads)

/**
 * Operational counters and byte-scan metrics collected during document
 * extraction. Zero-initialized and safe to aggregate across runs via add().
 */
struct ExtractionMetrics {
#define XSEL_DECLARE_FIELD(name) size_t name = 0;
  XSEL_METRICS_FIELDS(XSEL_DECLARE_FIELD)
#undef XSEL_DECLARE_FIELD

  void reset() noexcept { *this = ExtractionMetrics{}; }

  void add(const ExtractionMetrics &other) noexcept {
#define XSEL_ADD_FIELD(name) name += other.name;
    XSEL_METRICS_FIELDS(XSEL_ADD_FIELD)
#undef XSEL_ADD_FIELD
  }

  [[nodiscard]] jsoncons::json to_json() const {
    jsoncons::json out = jsoncons::json::object();
#define XSEL_JSON_FIELD(name) out.insert_or_assign(#name, name);
    XSEL_METRICS_FIELDS(XSEL_JSON_FIELD)
#undef XSEL_JSON_FIELD
    return out;
  }
};

} // namespace scraper
