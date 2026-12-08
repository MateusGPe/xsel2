#pragma once

#include "warc/warc_record.hpp"

#include <jsoncons/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xsel::warc {

/// Parses a comma-separated filter list; "all" returns an empty vector.
[[nodiscard]] std::vector<std::string> parse_csv_filter(std::string_view csv);

/// Parses status filter ("2xx", "200,301", "200-299", or "all").
[[nodiscard]] std::vector<std::pair<int, int>>
parse_status_filter(std::string_view csv);

/// Extracts lowercased host (without port) from an HTTP(S) URI.
[[nodiscard]] std::string extract_uri_host(std::string_view uri);

/// Returns true if `rec` satisfies all constraints in `filter`.
[[nodiscard]] bool matches_warc_filter(const WarcRecord &rec,
                                       const WarcFilter &filter);

/// Builds the standard WARC output envelope with `result`.
[[nodiscard]] jsoncons::json make_warc_envelope(const WarcRecord &rec,
                                                jsoncons::json result);

/// Builds the standard WARC error envelope with `error`.
[[nodiscard]] jsoncons::json make_warc_error_envelope(const WarcRecord &rec,
                                                      std::string error);

} // namespace xsel::warc
