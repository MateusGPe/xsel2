#include "cli/cli_options.hpp"
#include "common/file_utils.hpp"
#include <charconv>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace xsel::cli {

namespace fs = std::filesystem;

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
      << "      --strict-eidos     Fail visibly on Eidos exam gate failures\n"
      << "      --eidos-context <f> Apply Eidos RuntimeContext JSON overlay (repeatable)\n"
      << "      --eidos-fit-batch <files...> Fit one Eidos model across batch HTML files\n"
      << "      --eidos-model-out <p> Save fitted Eidos rules JSON to file\n"
      << "      --eidos-export-xsel2 <p> Export fitted model as xsel2 spec JSON\n"
      << "      --eidos-export-schema <fmt> Export schema (json_schema|pydantic|typescript)\n"
      << "      --eidos-emit-template <d> Emit HTML template (jinja2|mustache)\n"
      << "      --eidos-inspect <p> Write visual Eidos HTML inspection overlay\n"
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

namespace {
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

} // namespace

CliOptions parse_args(const std::vector<std::string_view> &args) {
  CliOptions opts;
  std::string first_error;
  for (size_t i = 1; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    if (arg == "-h" || arg == "--help") {
      opts.help = true;
      return opts;
    }
    try {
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
    } else if (arg == "--strict-eidos") {
      opts.strict_eidos = true;
    } else if (arg == "--eidos-context") {
      opts.eidos_context_files.push_back(require_flag_value(args, i));
    } else if (arg == "--eidos-fit-batch") {
      opts.has_eidos_fit_batch = true;
      while (i + 1 < args.size() && !args[i + 1].starts_with('-')) {
        opts.eidos_fit_files.emplace_back(args[++i]);
      }
    } else if (arg == "--eidos-model-out") {
      opts.eidos_model_out = require_flag_value(args, i);
    } else if (arg == "--eidos-export-xsel2") {
      opts.eidos_export_xsel2 = require_flag_value(args, i);
    } else if (arg == "--eidos-export-schema") {
      opts.eidos_export_schema = require_flag_value(args, i);
    } else if (arg == "--eidos-emit-template") {
      opts.eidos_emit_template = require_flag_value(args, i);
    } else if (arg == "--eidos-inspect") {
      opts.eidos_inspect_out = require_flag_value(args, i);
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
    } catch (const std::exception &e) {
      if (first_error.empty()) {
        first_error = e.what();
      }
    }
  }
  if (!first_error.empty()) {
    throw std::runtime_error(first_error);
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
    if (opts.has_html || opts.has_batch || opts.has_warc || mode_count > 0 ||
        opts.has_batch_format || opts.threads != 1) {
      throw std::runtime_error(
          "--pack-warc cannot be combined with --html, --batch, --warc, or extraction/batch flags.");
    }
    return;
  }
  if (opts.has_eidos_fit_batch) {
    if (opts.eidos_fit_files.empty()) {
      throw std::runtime_error(
          "--eidos-fit-batch requires at least one input file.");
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
  if (opts.batch_format == BatchFormat::OutDir && opts.out_dir.empty()) {
    throw std::runtime_error("--out-dir requires a non-empty directory path.");
  }
}

} // namespace xsel::cli
