#pragma once

#include <cstddef>
#include <istream>
#include <jsoncons/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xsel::cli {

enum class BatchFormat { Ndjson, JsonArray, JsonObject, OutDir };

struct CliOptions {
  bool help = false;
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
  bool strict_eidos = false;
  std::vector<std::string> eidos_context_files;
  bool has_eidos_fit_batch = false;
  std::vector<std::string> eidos_fit_files;
  std::string eidos_model_out;
  std::string eidos_export_xsel2;
  std::string eidos_export_schema;
  std::string eidos_emit_template;
  std::string eidos_inspect_out;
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

void print_usage();
std::string read_stream(std::istream &in);
std::string read_file_strict(const std::string &path);
std::string read_arg_or_file(std::string_view value);
CliOptions parse_args(const std::vector<std::string_view> &args);
void validate_options(const CliOptions &opts);

} // namespace xsel::cli
