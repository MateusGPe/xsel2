#pragma once

#include <cstddef>
#include <jsoncons/json.hpp>

namespace scraper {

/**
 * Operational counters and byte-scan metrics collected during document
 * extraction. Zero-initialized and safe to aggregate across runs via add().
 */
struct ExtractionMetrics {
  size_t bytes_scanned = 0;

  // js_block / js_blocks
  size_t js_block_attempts = 0;
  size_t js_block_hits = 0;
  size_t js_block_prefix_misses = 0;
  size_t js_block_unbalanced = 0;
  size_t js_block_limit_exceeded = 0;

  // parse_js (digger) & lenient json_parse
  size_t parse_js_attempts = 0;
  size_t parse_js_empty = 0;
  size_t parse_js_partial = 0;
  size_t parse_js_depth_overflows = 0;
  size_t parse_js_limit_exceeded = 0;

  // json_parse / csv_parse / parse_devalue / parse_rsc / parse_m3u8
  size_t json_parse_failures = 0;
  size_t csv_parse_failures = 0;
  size_t structured_parse_failures = 0;

  void reset() noexcept { *this = ExtractionMetrics{}; }

  void add(const ExtractionMetrics &other) noexcept {
    bytes_scanned += other.bytes_scanned;
    js_block_attempts += other.js_block_attempts;
    js_block_hits += other.js_block_hits;
    js_block_prefix_misses += other.js_block_prefix_misses;
    js_block_unbalanced += other.js_block_unbalanced;
    js_block_limit_exceeded += other.js_block_limit_exceeded;
    parse_js_attempts += other.parse_js_attempts;
    parse_js_empty += other.parse_js_empty;
    parse_js_partial += other.parse_js_partial;
    parse_js_depth_overflows += other.parse_js_depth_overflows;
    parse_js_limit_exceeded += other.parse_js_limit_exceeded;
    json_parse_failures += other.json_parse_failures;
    csv_parse_failures += other.csv_parse_failures;
    structured_parse_failures += other.structured_parse_failures;
  }

  [[nodiscard]] jsoncons::json to_json() const {
    jsoncons::json out = jsoncons::json::object();
    out.insert_or_assign("bytes_scanned", bytes_scanned);
    out.insert_or_assign("js_block_attempts", js_block_attempts);
    out.insert_or_assign("js_block_hits", js_block_hits);
    out.insert_or_assign("js_block_prefix_misses", js_block_prefix_misses);
    out.insert_or_assign("js_block_unbalanced", js_block_unbalanced);
    out.insert_or_assign("js_block_limit_exceeded", js_block_limit_exceeded);
    out.insert_or_assign("parse_js_attempts", parse_js_attempts);
    out.insert_or_assign("parse_js_empty", parse_js_empty);
    out.insert_or_assign("parse_js_partial", parse_js_partial);
    out.insert_or_assign("parse_js_depth_overflows", parse_js_depth_overflows);
    out.insert_or_assign("parse_js_limit_exceeded", parse_js_limit_exceeded);
    out.insert_or_assign("json_parse_failures", json_parse_failures);
    out.insert_or_assign("csv_parse_failures", csv_parse_failures);
    out.insert_or_assign("structured_parse_failures",
                         structured_parse_failures);
    return out;
  }
};

} // namespace scraper
