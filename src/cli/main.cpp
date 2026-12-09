#include "cli/cli_common.hpp"
#include "common/file_utils.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#ifdef XSEL_USE_WARC
#include "warc/byte_source.hpp"
#include "warc/warc_pipeline.hpp"
#include "warc/warc_reader.hpp"
#include "warc/warc_record.hpp"
#include "warc/warc_writer.hpp"
#endif
#include <algorithm>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <jsoncons/json.hpp>
#include <limits>
#include <lxml2-query.h>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

namespace fs = std::filesystem;

enum class BatchFormat { Ndjson, JsonArray, JsonObject, OutDir };

struct CliOptions {
  std::string dsl_path;
  std::string dsl_eval;
  bool has_eval = false;
  std::string scraper_name;
  std::string selector;
  std::string html_input;
  bool has_html = false;
  bool compact = false;

  std::vector<std::string> batch_files;
  bool has_batch = false;
  std::vector<std::string> warc_files;
  bool has_warc = false;
  std::string warc_types = "response,resource";
  std::string warc_statuses = "2xx";
  std::string warc_content_types =
      "text/html,application/xhtml+xml,application/xml,text/xml";
  std::string warc_url_prefix;
  std::string warc_host;
  size_t warc_max_records = 0;
  size_t warc_max_record_bytes = 64ULL * 1024ULL * 1024ULL;
  bool strict_warc = false;
  bool has_pack_warc = false;
  std::string pack_warc_out;
  std::vector<std::string> pack_inputs;
  std::string pack_ndjson;
  std::string pack_base_url = "file://";
  bool pack_gzip = false;
  BatchFormat batch_format = BatchFormat::Ndjson;
  bool has_batch_format = false;
  std::string out_dir;
  int threads = 1;
  bool emit_metrics = false;
  std::string metrics_file;
  bool strict_js = false;
  size_t max_scan_bytes = 0;
  size_t max_digger_tokens = 0;
  size_t js_timeout_ms = 0;
  size_t js_memory_mb = 0;
  std::string js_url;
  std::string js_shim_config_json;
  bool js_debug = false;
  bool js_detect_mocks = false;
  bool js_strict_missing = false;
  bool js_auto_stub_missing = false;
  bool js_shim_state = false;
  std::string js_trace_file;
  std::string js_state_file;
  std::vector<std::pair<std::string, jsoncons::json>> js_mocks;
};

struct BatchResult {
  std::string file;
  jsoncons::json data;
  std::string error;
};

void print_usage() {
  std::cout
      << "xsel2 - High-Performance HTML/XML Scraping CLI\n\n"
      << "Usage:\n"
      << "  xsel2 (-d <file> [-n <scraper>] | -e <dsl> [-n <scraper>] | -s <css>) [--html <file|str|->] [-c]\n"
      << "  xsel2 (-d <file> [-n <scraper>] | -e <dsl> [-n <scraper>] | -s <css>) --batch <file1> [<file2> ...]\n"
      << "        [--ndjson | --json-array | --json-object | --out-dir <dir>] [-j <N>] [-c]\n"
      << "  xsel2 (-d <file> [-n <scraper>] | -e <dsl> [-n <scraper>] | -s <css>) --warc <file1|-> [<file2> ...]\n"
      << "        [--warc-type <types>] [--warc-status <codes>] [--warc-content-type <mimes>]\n"
      << "        [--warc-url <prefix>] [--warc-host <host>] [--warc-max-records <N>] [--strict-warc] [-j <N>] [-c]\n"
      << "  xsel2 --pack-warc <out.warc|out.warc.gz|-> (--pack-inputs <paths...> | --pack-ndjson <file|->)\n"
      << "        [--pack-base-url <url>] [--pack-gzip]\n\n"
      << "Options:\n"
      << "  -d, --dsl <file>       Path to a .dsl file\n"
      << "  -e, --eval <dsl>       Inline DSL string\n"
      << "  -n, --name <scraper>   Scraper name in the DSL (runs all if omitted)\n"
      << "  -s, --selector <css>   Quick single-selector extraction\n"
      << "      --html <input>     HTML file, inline string, or '-' for stdin (defaults to stdin)\n"
      << "  -c, --compact          Emit compact single-line JSON\n"
      << "      --batch <files...> Process one or more HTML/XML files\n"
      << "      --warc <files...>  Process .warc / .warc.gz / .warc.zst / .wacz files (or '-' for stdin)\n"
      << "      --pack-warc <out>  Create/pack a .warc or .warc.gz file (or '-' for stdout)\n"
      << "      --pack-inputs <p..> Local files or directories to pack as resource records\n"
      << "      --pack-ndjson <f|-> NDJSON HTTP response manifest to pack (or '-' for stdin)\n"
      << "      --pack-base-url <u> Base URL prefix for --pack-inputs (default: file://)\n"
      << "      --pack-gzip        Force gzip compression for --pack-warc\n"
      << "      --warc-type <csv>  Filter WARC-Type (default: response,resource; 'all' for any)\n"
      << "      --warc-status <csv> Filter HTTP status (default: 2xx; e.g. 200,301 or 'all')\n"
      << "      --warc-content-type <csv> Filter Content-Type MIME (default: HTML/XML; 'all' for any)\n"
      << "      --warc-url <pfx>   Filter WARC-Target-URI by prefix\n"
      << "      --warc-host <host> Filter WARC-Target-URI by host\n"
      << "      --warc-max-records <N> Stop after N matching records (0 = unlimited)\n"
      << "      --warc-max-record-bytes <N> Max record payload bytes (default: 67108864, 0 = unlimited)\n"
      << "      --strict-warc      Fail on malformed WARC records or scrape errors\n"
      << "      --ndjson           Batch output: one JSON line per file (default)\n"
      << "      --json-array       Batch output: single JSON array\n"
      << "      --json-object      Batch output: single JSON object keyed by file path\n"
      << "      --out-dir <dir>    Batch output: write <dir>/<filename>.json per file\n"
      << "  -j, --threads <N>      Worker threads for --batch (default: 1, 0 = auto)\n"
      << "      --metrics          Print JSON extraction metrics to stderr\n"
      << "      --metrics-file <p> Write JSON extraction metrics to file\n"
      << "      --strict-js        Fail visibly on js_block/parse_js degradation\n"
      << "      --max-scan-bytes <N>    Cap bytes scanned by js_block (0 = unlimited)\n"
      << "      --max-digger-tokens <N> Cap tokens parsed by parse_js (0 = unlimited)\n"
      << "      --js-debug         Enable JS debug tracing (calls, DOM mutations, missing access, console)\n"
      << "      --js-detect-mocks  Auto-stub missing JS accesses and print suggested mocks to stderr\n"
      << "      --js-trace-file <p> Write JSON JS debug trace report to file\n"
      << "      --js-shim-state    Print recovered JS shim state JSON to stderr\n"
      << "      --js-state-file <p> Write recovered JS shim state JSON to file\n"
      << "      --js-strict-missing Throw on missing JS property/method access\n"
      << "      --js-auto-stub-missing Auto-stub missing JS property/method access\n"
      << "      --js-mock <path=json> Mock a JS dotted path before script execution (repeatable)\n"
      << "  -h, --help             Print this help message\n";
}

std::string read_stream(std::istream &in) {
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string read_file_strict(const std::string &path) {
  std::error_code ec;
  if (fs::is_directory(path, ec)) {
    throw std::runtime_error("Path is a directory, not a file: " + path);
  }
  return xsel::common::read_file_bytes(path);
}

std::string read_arg_or_file(std::string_view value) {
  if (value == "-") {
    return read_stream(std::cin);
  }
  std::error_code ec;
  if (std::filesystem::is_directory(std::filesystem::path(value), ec)) {
    throw std::runtime_error("Path is a directory: " + std::string(value));
  }
  std::ifstream probe{std::string(value)};
  if (probe.is_open()) {
    return read_stream(probe);
  }
  return std::string(value);
}

std::string require_flag_value(const std::vector<std::string_view> &args,
                               size_t &i) {
  if (i + 1 >= args.size()) {
    throw std::runtime_error("Missing value for flag: " +
                             std::string(args[i]));
  }
  return std::string(args[++i]);
}

int parse_non_negative_int(std::string_view s, std::string_view flag) {
  int val = 0;
  const char *begin = s.data();
  const char *end = begin + s.size();
  auto [ptr, ec] = std::from_chars(begin, end, val);
  if (ec != std::errc{} || ptr != end || val < 0) {
    throw std::runtime_error("Invalid non-negative integer for " +
                             std::string(flag) + ": " + std::string(s));
  }
  return val;
}

size_t parse_non_negative_size(std::string_view s, std::string_view flag) {
  size_t val = 0;
  const char *begin = s.data();
  const char *end = begin + s.size();
  auto [ptr, ec] = std::from_chars(begin, end, val);
  if (ec != std::errc{} || ptr != end) {
    throw std::runtime_error("Invalid non-negative integer for " +
                             std::string(flag) + ": " + std::string(s));
  }
  return val;
}

void set_batch_format(CliOptions &opts, BatchFormat fmt,
                      std::string_view flag) {
  if (opts.has_batch_format) {
    throw std::runtime_error("Conflicting batch output format flag: " +
                             std::string(flag));
  }
  opts.batch_format = fmt;
  opts.has_batch_format = true;
}

CliOptions parse_args(const std::vector<std::string_view> &args) {
  CliOptions opts;
  for (size_t i = 1; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    if (arg == "-d" || arg == "--dsl") {
      opts.dsl_path = require_flag_value(args, i);
    } else if (arg == "-e" || arg == "--eval") {
      opts.dsl_eval = require_flag_value(args, i);
      opts.has_eval = true;
    } else if (arg == "-n" || arg == "--name") {
      opts.scraper_name = require_flag_value(args, i);
    } else if (arg == "-s" || arg == "--selector") {
      opts.selector = require_flag_value(args, i);
    } else if (arg == "--html") {
      opts.html_input = require_flag_value(args, i);
      opts.has_html = true;
    } else if (arg == "-c" || arg == "--compact") {
      opts.compact = true;
    } else if (arg == "--batch") {
      opts.has_batch = true;
      while (i + 1 < args.size() && !args[i + 1].starts_with('-')) {
        opts.batch_files.emplace_back(args[++i]);
      }
    } else if (arg == "--warc") {
      opts.has_warc = true;
      while (i + 1 < args.size() &&
             (args[i + 1] == "-" || !args[i + 1].starts_with('-'))) {
        opts.warc_files.emplace_back(args[++i]);
      }
    } else if (arg == "--warc-type") {
      opts.warc_types = require_flag_value(args, i);
    } else if (arg == "--warc-status") {
      opts.warc_statuses = require_flag_value(args, i);
    } else if (arg == "--warc-content-type") {
      opts.warc_content_types = require_flag_value(args, i);
    } else if (arg == "--warc-url") {
      opts.warc_url_prefix = require_flag_value(args, i);
    } else if (arg == "--warc-host") {
      opts.warc_host = require_flag_value(args, i);
    } else if (arg == "--warc-max-records") {
      opts.warc_max_records =
          parse_non_negative_size(require_flag_value(args, i), arg);
    } else if (arg == "--warc-max-record-bytes") {
      opts.warc_max_record_bytes =
          parse_non_negative_size(require_flag_value(args, i), arg);
    } else if (arg == "--strict-warc") {
      opts.strict_warc = true;
    } else if (arg == "--pack-warc") {
      opts.has_pack_warc = true;
      opts.pack_warc_out = require_flag_value(args, i);
    } else if (arg == "--pack-inputs") {
      while (i + 1 < args.size() && !args[i + 1].starts_with('-')) {
        opts.pack_inputs.emplace_back(args[++i]);
      }
    } else if (arg == "--pack-ndjson") {
      opts.pack_ndjson = require_flag_value(args, i);
    } else if (arg == "--pack-base-url") {
      opts.pack_base_url = require_flag_value(args, i);
    } else if (arg == "--pack-gzip") {
      opts.pack_gzip = true;
    } else if (arg == "--ndjson") {
      set_batch_format(opts, BatchFormat::Ndjson, arg);
    } else if (arg == "--json-array") {
      set_batch_format(opts, BatchFormat::JsonArray, arg);
    } else if (arg == "--json-object") {
      set_batch_format(opts, BatchFormat::JsonObject, arg);
    } else if (arg == "--out-dir") {
      set_batch_format(opts, BatchFormat::OutDir, arg);
      opts.out_dir = require_flag_value(args, i);
    } else if (arg == "-j" || arg == "--threads") {
      opts.threads = parse_non_negative_int(require_flag_value(args, i), arg);
    } else if (arg == "--metrics") {
      opts.emit_metrics = true;
    } else if (arg == "--metrics-file") {
      opts.metrics_file = require_flag_value(args, i);
    } else if (arg == "--strict-js") {
      opts.strict_js = true;
    } else if (arg == "--max-scan-bytes") {
      opts.max_scan_bytes =
          parse_non_negative_size(require_flag_value(args, i), arg);
    } else if (arg == "--max-digger-tokens") {
      opts.max_digger_tokens =
          parse_non_negative_size(require_flag_value(args, i), arg);
    } else if (arg == "--js-timeout-ms") {
      opts.js_timeout_ms =
          parse_non_negative_size(require_flag_value(args, i), arg);
    } else if (arg == "--js-memory-mb") {
      opts.js_memory_mb =
          parse_non_negative_size(require_flag_value(args, i), arg);
    } else if (arg == "--js-url") {
      opts.js_url = require_flag_value(args, i);
    } else if (arg == "--js-shim-config") {
      opts.js_shim_config_json = require_flag_value(args, i);
    } else if (arg == "--js-debug") {
      opts.js_debug = true;
    } else if (arg == "--js-detect-mocks") {
      opts.js_detect_mocks = true;
      opts.js_auto_stub_missing = true;
      opts.js_debug = true;
    } else if (arg == "--js-trace-file") {
      opts.js_trace_file = require_flag_value(args, i);
      opts.js_debug = true;
    } else if (arg == "--js-shim-state") {
      opts.js_shim_state = true;
    } else if (arg == "--js-state-file") {
      opts.js_state_file = require_flag_value(args, i);
      opts.js_shim_state = true;
    } else if (arg == "--js-strict-missing") {
      opts.js_strict_missing = true;
      opts.js_debug = true;
    } else if (arg == "--js-auto-stub-missing") {
      opts.js_auto_stub_missing = true;
      opts.js_debug = true;
    } else if (arg == "--js-mock") {
      std::string kv = require_flag_value(args, i);
      size_t eq = kv.find('=');
      if (eq == std::string::npos || eq == 0) {
        throw std::runtime_error(
            "--js-mock expects <path=json>, got: " + kv);
      }
      std::string path = kv.substr(0, eq);
      std::string raw_val = kv.substr(eq + 1);
      jsoncons::json jval = jsoncons::json::null();
      try {
        jval = jsoncons::json::parse(raw_val);
      } catch (...) {
        jval = jsoncons::json(raw_val);
      }
      opts.js_mocks.emplace_back(std::move(path), std::move(jval));
    } else {
      throw std::runtime_error("Unknown flag: " + std::string(arg));
    }
  }
  return opts;
}

void validate_options(const CliOptions &opts) {
  const int mode_count = (!opts.dsl_path.empty() ? 1 : 0) +
                         (opts.has_eval ? 1 : 0) +
                         (!opts.selector.empty() ? 1 : 0);
  if (mode_count > 1) {
    throw std::runtime_error(
        "--dsl, --eval, and --selector are mutually exclusive.");
  }
  if (opts.has_pack_warc) {
    if (opts.pack_inputs.empty() && opts.pack_ndjson.empty()) {
      throw std::runtime_error(
          "--pack-warc requires --pack-inputs or --pack-ndjson.");
    }
    if (opts.has_html || opts.has_batch || opts.has_warc) {
      throw std::runtime_error(
          "--pack-warc cannot be combined with --html, --batch, or --warc.");
    }
    return;
  }
  if (mode_count == 0) {
    throw std::runtime_error(
        "--dsl (-d), --eval (-e), or --selector (-s) is required.");
  }
  if (opts.has_html && opts.has_batch) {
    throw std::runtime_error("--html and --batch are mutually exclusive.");
  }
  if (opts.has_html && opts.has_warc) {
    throw std::runtime_error("--html and --warc are mutually exclusive.");
  }
  if (opts.has_batch && opts.has_warc) {
    throw std::runtime_error("--batch and --warc are mutually exclusive.");
  }
  if (opts.has_batch && opts.batch_files.empty()) {
    throw std::runtime_error("--batch requires at least one input file.");
  }
  if (opts.has_warc && opts.warc_files.empty()) {
    throw std::runtime_error("--warc requires at least one input file.");
  }
  if (!opts.has_batch && !opts.has_warc &&
      (opts.has_batch_format || opts.threads != 1)) {
    throw std::runtime_error(
        "Batch output/thread flags require --batch.");
  }
}

/// Holds either a compiled selector pipeline or parsed DSL scrapers so each
/// worker thread can own an independent copy without sharing mutable state.
struct ScraperTemplate {
  bool use_selector = false;
  scraper::ScraperBuilder selector_builder;
  absl::flat_hash_map<std::string, scraper::ScraperBuilder> dsl_scrapers;
  std::string scraper_name;

  void set_js_url(const std::string &url) {
    if (use_selector) {
      selector_builder.set_js_url(url);
      return;
    }
    for (auto &[name, builder] : dsl_scrapers) {
      (void)name;
      builder.set_js_url(url);
    }
  }

  jsoncons::json run(std::string_view html) {
    if (use_selector) {
      return selector_builder.scrape_from_string(html);
    }
    return xsel::cli::run_dsl_scrapers(dsl_scrapers, scraper_name, html);
  }

  scraper::ExtractionMetrics collect_metrics() const {
    if (use_selector) {
      return selector_builder.metrics();
    }
    scraper::ExtractionMetrics total;
    if (!scraper_name.empty()) {
      auto it = dsl_scrapers.find(scraper_name);
      if (it != dsl_scrapers.end()) {
        total.add(it->second.metrics());
      }
      return total;
    }
    for (const auto &[name, builder] : dsl_scrapers) {
      (void)name;
      total.add(builder.metrics());
    }
    return total;
  }
};

void configure_builder(scraper::ScraperBuilder &b, const CliOptions &opts) {
  if (opts.strict_js) {
    b.set_strict_js(true);
    b.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  }
  if (opts.max_scan_bytes > 0) {
    b.set_max_scan_bytes(opts.max_scan_bytes);
  }
  if (opts.max_digger_tokens > 0) {
    b.set_max_digger_tokens(opts.max_digger_tokens);
  }
  if (opts.js_timeout_ms > 0) {
    b.set_js_timeout_ms(opts.js_timeout_ms);
  }
  if (opts.js_memory_mb > 0) {
    b.set_js_memory_limit(opts.js_memory_mb * 1024ULL * 1024ULL);
  }
  if (!opts.js_url.empty()) {
    b.set_js_url(opts.js_url);
  }
  if (!opts.js_shim_config_json.empty()) {
    b.set_js_shim_config(scraper::js::json_to_shim_config(
        jsoncons::json::parse(opts.js_shim_config_json)));
  }
  if (opts.js_detect_mocks) {
    b.set_js_debug(scraper::js::JsDebugConfig::detect_mocks(/*echo_stderr=*/false));
  } else if (opts.js_debug) {
    auto mode = scraper::js::MissingAccessMode::LogOnly;
    if (opts.js_strict_missing) {
      mode = scraper::js::MissingAccessMode::StrictThrow;
    } else if (opts.js_auto_stub_missing) {
      mode = scraper::js::MissingAccessMode::AutoStub;
    }
    b.set_js_debug(scraper::js::JsDebugConfig::all(mode, /*echo_stderr=*/false));
  }
  for (const auto &[path, val] : opts.js_mocks) {
    b.js_mock_value(path, val);
  }
}

template <typename Fn>
void visit_template_scrapers(const ScraperTemplate &tpl, Fn &&fn) {
  if (tpl.use_selector) {
    fn(tpl.selector_builder);
  } else if (!tpl.scraper_name.empty()) {
    auto it = tpl.dsl_scrapers.find(tpl.scraper_name);
    if (it != tpl.dsl_scrapers.end()) {
      fn(it->second);
    }
  } else {
    for (const auto &[name, builder] : tpl.dsl_scrapers) {
      (void)name;
      fn(builder);
    }
  }
}

void write_json_file(const std::string &path, const jsoncons::json &j,
                     std::string_view label) {
  std::ofstream ofs{path};
  if (!ofs.is_open()) {
    throw std::runtime_error("Cannot write " + std::string(label) + ": " + path);
  }
  ofs << j.to_string() << '\n';
}

void append_js_debug_report(scraper::js::JsDebugReport &dst,
                          const scraper::js::JsDebugReport &src) {
  dst.calls.insert(dst.calls.end(), src.calls.begin(), src.calls.end());
  dst.mutations.insert(dst.mutations.end(), src.mutations.begin(),
                       src.mutations.end());
  dst.missing_accesses.insert(dst.missing_accesses.end(),
                              src.missing_accesses.begin(),
                              src.missing_accesses.end());
  dst.console_logs.insert(dst.console_logs.end(), src.console_logs.begin(),
                          src.console_logs.end());
  dst.needed_mocks.insert(dst.needed_mocks.end(), src.needed_mocks.begin(),
                          src.needed_mocks.end());
  dst.mocked_paths.insert(dst.mocked_paths.end(), src.mocked_paths.begin(),
                          src.mocked_paths.end());
  dst.dropped_entries += src.dropped_entries;
}

scraper::js::JsDebugReport collect_js_debug_report(const ScraperTemplate &tpl) {
  scraper::js::JsDebugReport merged;
  visit_template_scrapers(tpl, [&](const scraper::Scraper &s) {
    append_js_debug_report(merged, s.js_debug_report());
  });
  return merged;
}

scraper::js::JsShimState collect_js_shim_state(const ScraperTemplate &tpl) {
  scraper::js::JsShimState out;
  visit_template_scrapers(tpl, [&](const scraper::Scraper &s) {
    const auto &st = s.js_shim_state();
    for (const auto &[k, v] : st.local_storage) out.local_storage[k] = v;
    for (const auto &[k, v] : st.session_storage) out.session_storage[k] = v;
    for (const auto &[k, v] : st.cookies) out.cookies[k] = v;
    if (!st.location_href.empty()) out.location_href = st.location_href;
    if (st.history_length > 1) out.history_length = st.history_length;
    if (!st.history_state.is_null()) out.history_state = st.history_state;
    out.fetch_requests.insert(out.fetch_requests.end(),
                              st.fetch_requests.begin(), st.fetch_requests.end());
    out.beacons.insert(out.beacons.end(), st.beacons.begin(), st.beacons.end());
    for (const auto &pe : st.performance_entries.array_range()) {
      out.performance_entries.push_back(pe);
    }
    for (const auto &kv : st.window_globals.object_range()) {
      out.window_globals.insert_or_assign(kv.key(), kv.value());
    }
    for (const auto &[k, v] : st.extra) out.extra[k] = v;
  });
  return out;
}

void emit_js_debug_report(const CliOptions &opts,
                          const scraper::js::JsDebugReport &merged) {
  if (!opts.js_debug && opts.js_trace_file.empty()) {
    return;
  }
  if (!opts.js_trace_file.empty()) {
    write_json_file(opts.js_trace_file, merged.to_json(), "JS trace file");
  } else if (opts.js_debug) {
    std::cerr << "[xsel2:js_debug] calls=" << merged.calls.size()
              << " mutations=" << merged.mutations.size()
              << " missing=" << merged.missing_accesses.size()
              << " needed_mocks=" << merged.needed_mocks.size()
              << " console=" << merged.console_logs.size() << '\n';
    if (opts.js_detect_mocks) {
      for (const auto &nm : merged.needed_mocks) {
        std::cerr << "[xsel2:needed_mock] (" << nm.kind << " x" << nm.count
                  << ") dsl=" << nm.suggested_dsl
                  << " | cli=" << nm.suggested_cli << '\n';
      }
    }
  }
}

void emit_js_debug_if_requested(const CliOptions &opts,
                                const ScraperTemplate &tpl) {
  if (opts.js_debug || !opts.js_trace_file.empty()) {
    emit_js_debug_report(opts, collect_js_debug_report(tpl));
  }
  if (opts.js_shim_state || !opts.js_state_file.empty()) {
    jsoncons::json sj = collect_js_shim_state(tpl).to_json();
    if (!opts.js_state_file.empty()) {
      write_json_file(opts.js_state_file, sj, "JS shim state file");
    } else {
      std::cerr << "[xsel2:js_shim_state] " << sj.to_string() << '\n';
    }
  }
}

void emit_metrics_if_requested(const CliOptions &opts,
                               const scraper::ExtractionMetrics &metrics) {
  if (!opts.emit_metrics && opts.metrics_file.empty()) {
    return;
  }
  const jsoncons::json mj = metrics.to_json();
  if (opts.emit_metrics) {
    std::cerr << mj.to_string() << '\n';
  }
  if (!opts.metrics_file.empty()) {
    write_json_file(opts.metrics_file, mj, "metrics file");
  }
}

ScraperTemplate build_template(const CliOptions &opts) {
  ScraperTemplate tpl;
  tpl.scraper_name = opts.scraper_name;
  if (!opts.selector.empty()) {
    tpl.use_selector = true;
    tpl.selector_builder = xsel::cli::make_quick_selector_builder(opts.selector);
    configure_builder(tpl.selector_builder, opts);
    return tpl;
  }

  scraper::dsl::DslParser parser;
  tpl.dsl_scrapers = opts.has_eval ? parser.parse(opts.dsl_eval)
                                   : parser.parse_file(opts.dsl_path);
  if (tpl.dsl_scrapers.empty()) {
    throw std::runtime_error(opts.has_eval ? "No scrapers found in DSL."
                                           : "No scrapers found in DSL file.");
  }
  if (!opts.scraper_name.empty() &&
      !tpl.dsl_scrapers.contains(opts.scraper_name)) {
    throw std::runtime_error("Scraper '" + opts.scraper_name + "' not found.");
  }
  for (auto &[name, builder] : tpl.dsl_scrapers) {
    (void)name;
    configure_builder(builder, opts);
  }
  return tpl;
}

size_t resolve_worker_count(int threads_arg,
                            size_t max_workers = std::numeric_limits<size_t>::max()) {
  size_t requested = static_cast<size_t>(threads_arg);
  if (requested == 0) {
    requested = std::thread::hardware_concurrency();
    if (requested == 0) {
      requested = 1;
    }
  }
  return std::min(requested, max_workers);
}

jsoncons::json make_batch_row(BatchResult &r) {
  jsoncons::json row = jsoncons::json::object();
  row.insert_or_assign("file", std::move(r.file));
  if (!r.error.empty()) {
    row.insert_or_assign("error", std::move(r.error));
  } else {
    row.insert_or_assign("result", std::move(r.data));
  }
  return row;
}

int write_batch_results(const CliOptions &opts,
                        std::vector<BatchResult> &results) {
  bool any_error = false;
  for (const auto &r : results) {
    if (!r.error.empty()) {
      any_error = true;
      break;
    }
  }

  switch (opts.batch_format) {
  case BatchFormat::Ndjson: {
    std::string out;
    for (auto &r : results) {
      jsoncons::json row = make_batch_row(r);
      out.clear();
      row.dump(out);
      std::cout << out << '\n';
    }
    break;
  }
  case BatchFormat::JsonArray: {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(results.size());
    for (auto &r : results) {
      arr.push_back(make_batch_row(r));
    }
    xsel::cli::print_json(arr, opts.compact);
    break;
  }
  case BatchFormat::JsonObject: {
    jsoncons::json obj = jsoncons::json::object();
    for (auto &r : results) {
      if (!r.error.empty()) {
        jsoncons::json err_obj = jsoncons::json::object();
        err_obj.insert_or_assign("error", std::move(r.error));
        obj.insert_or_assign(std::move(r.file), std::move(err_obj));
      } else {
        obj.insert_or_assign(std::move(r.file), std::move(r.data));
      }
    }
    xsel::cli::print_json(obj, opts.compact);
    break;
  }
  case BatchFormat::OutDir: {
    fs::create_directories(opts.out_dir);
    for (const auto &r : results) {
      if (!r.error.empty()) {
        std::cerr << "Error [" << r.file << "]: " << r.error << '\n';
        continue;
      }
      const fs::path out_path =
          fs::path(opts.out_dir) /
          (fs::path(r.file).filename().string() + ".json");
      std::ofstream ofs{out_path};
      if (!ofs.is_open()) {
        std::cerr << "Error: Cannot write output file: " << out_path << '\n';
        any_error = true;
        continue;
      }
      xsel::cli::write_json(ofs, r.data, opts.compact);
    }
    break;
  }
  }

  return any_error ? 1 : 0;
}

int run_batch(const CliOptions &opts, const ScraperTemplate &tpl) {
  const size_t n = opts.batch_files.size();
  const size_t num_workers = resolve_worker_count(opts.threads, n);

  if (num_workers > 1) {
    // Initialize DOM parser backend global state once before spawning worker threads.
    lxq::dom::ensureInit();
  }

  std::vector<BatchResult> results(n);
  std::atomic<size_t> next_idx{0};
  scraper::ExtractionMetrics total_metrics;
  scraper::js::JsDebugReport total_js_debug;
  std::mutex metrics_mu;
  const bool want_js_debug = opts.js_debug || !opts.js_trace_file.empty();

  auto worker = [&]() {
    ScraperTemplate local_tpl = tpl;
    scraper::ExtractionMetrics worker_metrics;
    scraper::js::JsDebugReport worker_js_debug;
    while (true) {
      const size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
      if (idx >= n) {
        break;
      }
      const std::string &path = opts.batch_files[idx];
      results[idx].file = path;
      try {
        const std::string html = read_file_strict(path);
        results[idx].data = local_tpl.run(html);
        worker_metrics.add(local_tpl.collect_metrics());
        if (want_js_debug) {
          append_js_debug_report(worker_js_debug,
                                 collect_js_debug_report(local_tpl));
        }
      } catch (const std::exception &e) {
        results[idx].error = e.what();
      }
    }
    std::lock_guard<std::mutex> lock(metrics_mu);
    total_metrics.add(worker_metrics);
    if (want_js_debug) {
      append_js_debug_report(total_js_debug, worker_js_debug);
    }
  };

  if (num_workers == 1) {
    worker();
  } else {
    std::vector<std::thread> pool;
    pool.reserve(num_workers);
    for (size_t t = 0; t < num_workers; ++t) {
      pool.emplace_back(worker);
    }
    for (auto &t : pool) {
      t.join();
    }
  }

  const int rc = write_batch_results(opts, results);
  emit_metrics_if_requested(opts, total_metrics);
  if (want_js_debug) {
    emit_js_debug_report(opts, total_js_debug);
  }
  return rc;
}

#ifdef XSEL_USE_WARC
xsel::warc::WarcFilter build_warc_filter(const CliOptions &opts) {
  xsel::warc::WarcFilter filter;
  filter.warc_types = xsel::warc::parse_csv_filter(opts.warc_types);
  filter.status_ranges = xsel::warc::parse_status_filter(opts.warc_statuses);
  filter.content_types = xsel::warc::parse_csv_filter(opts.warc_content_types);
  filter.url_prefix = opts.warc_url_prefix;
  filter.host = opts.warc_host;
  filter.max_records = opts.warc_max_records;
  filter.strict = opts.strict_warc;
  return filter;
}

jsoncons::json scrape_warc_record(ScraperTemplate &tpl,
                                  const CliOptions &opts,
                                  const xsel::warc::WarcRecord &rec,
                                  bool &had_error) {
  try {
    if (opts.js_url.empty() && !rec.target_uri.empty()) {
      tpl.set_js_url(rec.target_uri);
    }
    jsoncons::json data = tpl.run(rec.body);
    return xsel::warc::make_warc_envelope(rec, std::move(data));
  } catch (const std::exception &e) {
    had_error = true;
    return xsel::warc::make_warc_error_envelope(rec, e.what());
  }
}

std::unique_ptr<xsel::warc::WarcReader>
open_warc_reader(const std::string &path, const xsel::warc::WarcLimits &limits) {
  if (path == "-") {
    return std::make_unique<xsel::warc::WarcReader>(
        std::make_unique<xsel::warc::IstreamByteSource>(std::cin), limits);
  }
  return xsel::warc::WarcReader::from_file(path, limits);
}

void emit_warc_collected_json(const CliOptions &opts,
                              std::vector<jsoncons::json> &collected) {
  if (opts.batch_format == BatchFormat::JsonArray) {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(collected.size());
    for (auto &e : collected) {
      arr.push_back(std::move(e));
    }
    xsel::cli::print_json(arr, opts.compact);
  } else if (opts.batch_format == BatchFormat::JsonObject) {
    jsoncons::json obj = jsoncons::json::object();
    size_t idx = 0;
    for (auto &e : collected) {
      std::string key = e.contains("url") ? e["url"].as<std::string>() : "";
      if (key.empty()) {
        key = "record_" + std::to_string(idx);
      }
      ++idx;
      obj.insert_or_assign(std::move(key), std::move(e));
    }
    xsel::cli::print_json(obj, opts.compact);
  }
}

void report_warc_parse_error(const std::string &path, const std::string &err,
                             bool strict, std::atomic<bool> &any_error) {
  if (err.empty()) {
    return;
  }
  any_error.store(true);
  if (strict) {
    throw std::runtime_error("WARC parse error in '" + path + "': " + err);
  }
  std::cerr << "Warning [" << path << "]: " << err << '\n';
}

int run_warc(const CliOptions &opts, const ScraperTemplate &tpl) {
  const xsel::warc::WarcFilter filter = build_warc_filter(opts);
  xsel::warc::WarcLimits limits;
  limits.max_record_bytes = opts.warc_max_record_bytes;

  const size_t num_workers = resolve_worker_count(opts.threads);

  if (num_workers > 1) {
    lxq::dom::ensureInit();
  }

  const bool stream_ndjson = (opts.batch_format == BatchFormat::Ndjson);
  const bool want_js_debug = opts.js_debug || !opts.js_trace_file.empty();
  if (opts.batch_format == BatchFormat::OutDir) {
    fs::create_directories(opts.out_dir);
  }

  scraper::ExtractionMetrics total_metrics;
  scraper::js::JsDebugReport total_js_debug;
  std::vector<jsoncons::json> collected;
  std::atomic<bool> any_error{false};
  std::atomic<bool> abort_requested{false};
  std::mutex out_mu;
  size_t out_index = 0;

  auto emit_envelope = [&](jsoncons::json env) {
    std::lock_guard<std::mutex> lock(out_mu);
    switch (opts.batch_format) {
    case BatchFormat::Ndjson: {
      std::string line;
      env.dump(line);
      std::cout << line << '\n';
      break;
    }
    case BatchFormat::JsonArray:
    case BatchFormat::JsonObject:
      collected.push_back(std::move(env));
      break;
    case BatchFormat::OutDir: {
      const fs::path out_path =
          fs::path(opts.out_dir) /
          ("record_" + std::to_string(out_index++) + ".json");
      std::ofstream ofs{out_path};
      if (!ofs.is_open()) {
        std::cerr << "Error: Cannot write output file: " << out_path << '\n';
        any_error.store(true);
        return;
      }
      xsel::cli::write_json(ofs, env, opts.compact);
      break;
    }
    }
  };

  if (num_workers <= 1) {
    ScraperTemplate local_tpl = tpl;
    size_t matched_count = 0;
    for (const std::string &path : opts.warc_files) {
      auto reader = open_warc_reader(path, limits);
      xsel::warc::WarcRecord rec;
      std::string err;
      while (reader->next(rec, err)) {
        if (!xsel::warc::matches_warc_filter(rec, filter)) {
          continue;
        }
        bool rec_err = false;
        jsoncons::json env = scrape_warc_record(local_tpl, opts, rec, rec_err);
        if (rec_err) {
          any_error.store(true);
          if (opts.strict_warc) {
            throw std::runtime_error(env["error"].as<std::string>());
          }
        }
        emit_envelope(std::move(env));
        ++matched_count;
        if (filter.max_records > 0 && matched_count >= filter.max_records) {
          break;
        }
      }
      report_warc_parse_error(path, err, opts.strict_warc, any_error);
      if (filter.max_records > 0 && matched_count >= filter.max_records) {
        break;
      }
    }
    total_metrics.add(local_tpl.collect_metrics());
    if (want_js_debug) {
      append_js_debug_report(total_js_debug, collect_js_debug_report(local_tpl));
    }
  } else {
    const size_t queue_cap = num_workers * 4;
    std::deque<xsel::warc::WarcRecord> queue;
    std::mutex queue_mu;
    std::condition_variable cv_not_full;
    std::condition_variable cv_not_empty;
    bool reader_done = false;
    std::string reader_fatal_error;

    auto worker = [&]() {
      ScraperTemplate local_tpl = tpl;
      scraper::ExtractionMetrics worker_metrics;
      scraper::js::JsDebugReport worker_js_debug;
      while (true) {
        xsel::warc::WarcRecord rec;
        {
          std::unique_lock<std::mutex> lock(queue_mu);
          cv_not_empty.wait(lock, [&]() {
            return !queue.empty() || reader_done || abort_requested.load();
          });
          if (abort_requested.load() || (queue.empty() && reader_done)) {
            break;
          }
          rec = std::move(queue.front());
          queue.pop_front();
          cv_not_full.notify_one();
        }
        bool rec_err = false;
        jsoncons::json env = scrape_warc_record(local_tpl, opts, rec, rec_err);
        if (rec_err) {
          any_error.store(true);
          if (opts.strict_warc) {
            abort_requested.store(true);
            cv_not_empty.notify_all();
            cv_not_full.notify_all();
            std::lock_guard<std::mutex> lock(queue_mu);
            if (reader_fatal_error.empty()) {
              reader_fatal_error = env["error"].as<std::string>();
            }
            break;
          }
        }
        emit_envelope(std::move(env));
      }
      worker_metrics.add(local_tpl.collect_metrics());
      if (want_js_debug) {
        append_js_debug_report(worker_js_debug,
                               collect_js_debug_report(local_tpl));
      }
      std::lock_guard<std::mutex> lock(out_mu);
      total_metrics.add(worker_metrics);
      if (want_js_debug) {
        append_js_debug_report(total_js_debug, worker_js_debug);
      }
    };

    std::vector<std::thread> pool;
    pool.reserve(num_workers);
    for (size_t t = 0; t < num_workers; ++t) {
      pool.emplace_back(worker);
    }

    size_t matched_count = 0;
    try {
      for (const std::string &path : opts.warc_files) {
        if (abort_requested.load()) {
          break;
        }
        auto reader = open_warc_reader(path, limits);
        xsel::warc::WarcRecord rec;
        std::string err;
        while (reader->next(rec, err)) {
          if (abort_requested.load()) {
            break;
          }
          if (!xsel::warc::matches_warc_filter(rec, filter)) {
            continue;
          }
          {
            std::unique_lock<std::mutex> lock(queue_mu);
            cv_not_full.wait(lock, [&]() {
              return queue.size() < queue_cap || abort_requested.load();
            });
            if (abort_requested.load()) {
              break;
            }
            queue.push_back(std::move(rec));
            cv_not_empty.notify_one();
          }
          ++matched_count;
          if (filter.max_records > 0 && matched_count >= filter.max_records) {
            break;
          }
        }
        report_warc_parse_error(path, err, opts.strict_warc, any_error);
        if (filter.max_records > 0 && matched_count >= filter.max_records) {
          break;
        }
      }
    } catch (const std::exception &e) {
      abort_requested.store(true);
      std::lock_guard<std::mutex> lock(queue_mu);
      if (reader_fatal_error.empty()) {
        reader_fatal_error = e.what();
      }
    }

    {
      std::lock_guard<std::mutex> lock(queue_mu);
      reader_done = true;
    }
    cv_not_empty.notify_all();
    cv_not_full.notify_all();
    for (auto &t : pool) {
      t.join();
    }
    if (!reader_fatal_error.empty()) {
      throw std::runtime_error(reader_fatal_error);
    }
  }

  if (!stream_ndjson) {
    emit_warc_collected_json(opts, collected);
  }

  emit_metrics_if_requested(opts, total_metrics);
  if (want_js_debug) {
    emit_js_debug_report(opts, total_js_debug);
  }
  return any_error.load() ? 1 : 0;
}

int run_pack_warc(const CliOptions &opts) {
  xsel::warc::WarcWriterOptions wopts;
  wopts.gzip = opts.pack_gzip;
  std::unique_ptr<xsel::warc::WarcWriter> writer =
      (opts.pack_warc_out == "-")
          ? xsel::warc::WarcWriter::to_stream(std::cout, wopts)
          : xsel::warc::WarcWriter::to_file(opts.pack_warc_out, wopts);

  if (!opts.pack_inputs.empty()) {
    xsel::warc::pack_paths_to_warc(*writer, opts.pack_inputs,
                                   opts.pack_base_url);
  }
  if (!opts.pack_ndjson.empty()) {
    if (opts.pack_ndjson == "-") {
      xsel::warc::pack_ndjson_to_warc(*writer, std::cin);
    } else {
      std::ifstream ifs(opts.pack_ndjson);
      if (!ifs.is_open()) {
        throw std::runtime_error("Cannot open --pack-ndjson file: " +
                                 opts.pack_ndjson);
      }
      xsel::warc::pack_ndjson_to_warc(*writer, ifs);
    }
  }
  writer->close();
  return 0;
}
#endif

std::vector<std::string_view> collect_args(int argc, char *argv[],
                                           std::vector<std::string> &storage) {
  std::vector<std::string_view> args;
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
  int win_argc = 0;
  LPWSTR *win_argv = CommandLineToArgvW(GetCommandLineW(), &win_argc);
  if (win_argv) {
    storage.reserve(static_cast<size_t>(win_argc));
    args.reserve(static_cast<size_t>(win_argc));
    for (int i = 0; i < win_argc; ++i) {
      int len = WideCharToMultiByte(CP_UTF8, 0, win_argv[i], -1, nullptr, 0,
                                    nullptr, nullptr);
      if (len > 1) {
        std::string s(static_cast<size_t>(len - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, win_argv[i], -1, s.data(), len, nullptr,
                            nullptr);
        storage.push_back(std::move(s));
      } else {
        storage.emplace_back();
      }
      args.emplace_back(storage.back());
    }
    LocalFree(win_argv);
    return args;
  }
#endif
  (void)storage;
  args.reserve(static_cast<size_t>(argc));
  for (int i = 0; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  return args;
}

} // namespace

int main(int argc, char *argv[]) {
  std::vector<std::string> utf8_args_storage;
  const std::vector<std::string_view> args =
      collect_args(argc, argv, utf8_args_storage);

  if (args.size() < 2) {
    print_usage();
    return 1;
  }
  for (size_t i = 1; i < args.size(); ++i) {
    if (args[i] == "-h" || args[i] == "--help") {
      print_usage();
      return 0;
    }
  }

  try {
    const CliOptions opts = parse_args(args);
    validate_options(opts);
    if (opts.has_pack_warc) {
#ifdef XSEL_USE_WARC
      return run_pack_warc(opts);
#else
      throw std::runtime_error("xsel2 was built without WARC support (XSEL_USE_WARC=OFF).");
#endif
    }
    ScraperTemplate tpl = build_template(opts);

    if (opts.has_batch) {
      return run_batch(opts, tpl);
    }
    if (opts.has_warc) {
#ifdef XSEL_USE_WARC
      return run_warc(opts, tpl);
#else
      throw std::runtime_error("xsel2 was built without WARC support (XSEL_USE_WARC=OFF).");
#endif
    }

    const std::string html =
        opts.has_html ? read_arg_or_file(opts.html_input) : read_stream(std::cin);
    xsel::cli::print_json(tpl.run(html), opts.compact);
    emit_metrics_if_requested(opts, tpl.collect_metrics());
    emit_js_debug_if_requested(opts, tpl);
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "Error: " << e.what() << '\n';
    return 1;
  }
}
