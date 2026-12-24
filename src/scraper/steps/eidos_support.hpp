#pragma once

#include "scraper/steps/eidos_steps.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/strings/match.h>
#include <absl/strings/str_join.h>
#include <eidos.h>
#include <eidos_lxq.hpp>
#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
#include <eidos_css.h>
#endif
#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace scraper::eidos_bridge {

struct ModelDeleter {
  void operator()(eidos_model_t *p) const noexcept {
    if (p != nullptr) {
      eidos_free_model(p);
    }
  }
};

struct ContextDeleter {
  void operator()(eidos_context_t *p) const noexcept {
    if (p != nullptr) {
      eidos_context_free(p);
    }
  }
};

struct StringDeleter {
  void operator()(char *p) const noexcept {
    if (p != nullptr) {
      eidos_free_string(p);
    }
  }
};

#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
struct CssStoreDeleter {
  void operator()(eidos_css_store_t *p) const noexcept {
    if (p != nullptr) {
      eidos_css_store_free(p);
    }
  }
};
using CssStorePtr = std::shared_ptr<eidos_css_store_t>;
#endif

using ModelPtr = std::shared_ptr<eidos_model_t>;
using ContextPtr = std::shared_ptr<eidos_context_t>;
using CStrPtr = std::unique_ptr<char, StringDeleter>;

inline std::string read_file_or_throw(const std::string &path,
                                      std::string_view label) {
  std::ifstream in(path, std::ios::binary);
  if (!in.is_open()) {
    throw std::runtime_error(std::string(label) + ": failed to open file '" +
                             path + "'");
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

inline bool looks_like_inline_json(std::string_view s) noexcept {
  for (char c : s) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      continue;
    }
    return c == '{' || c == '[';
  }
  return false;
}

inline std::string load_json_or_file(std::string_view spec_str,
                                     std::string_view label) {
  if (spec_str.empty()) {
    throw std::runtime_error(std::string(label) + ": empty JSON/file spec");
  }
  if (looks_like_inline_json(spec_str)) {
    return std::string(spec_str);
  }
  return read_file_or_throw(std::string(spec_str), label);
}

inline void atomic_write_file(const std::string &path,
                              std::string_view content) {
  namespace fs = std::filesystem;
  static std::atomic<uint64_t> counter{0};
  const fs::path target(path);
  if (target.has_parent_path() && !target.parent_path().empty()) {
    fs::create_directories(target.parent_path());
  }
  const fs::path tmp =
      target.string() + ".tmp." + std::to_string(counter.fetch_add(1));
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      throw std::runtime_error("Failed to open temp file for writing: '" +
                               tmp.string() + "'");
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out.good()) {
      out.close();
      std::error_code ec;
      fs::remove(tmp, ec);
      throw std::runtime_error("Failed to write temp file: '" + tmp.string() +
                               "'");
    }
  }
  std::error_code ec;
  fs::rename(tmp, target, ec);
  if (ec) {
    fs::remove(tmp, ec);
    throw std::runtime_error("Failed to rename temp file '" + tmp.string() +
                             "' to '" + target.string() + "'");
  }
}

inline std::string utc_now_iso8601() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm utc_tm{};
#if defined(_WIN32)
  gmtime_s(&utc_tm, &tt);
#else
  gmtime_r(&tt, &utc_tm);
#endif
  std::ostringstream ss;
  ss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%SZ");
  return ss.str();
}

inline void write_model_meta_sidecar(const std::string &meta_path,
                                     const std::string &fit_mode,
                                     size_t doc_count,
                                     const std::string &model_path = "") {
  if (meta_path.empty()) {
    return;
  }
  jsoncons::json meta = jsoncons::json::object();
  meta.insert_or_assign("xsel2_meta_version", 1);
  meta.insert_or_assign("fit_mode", fit_mode);
  meta.insert_or_assign("doc_count", doc_count);
  meta.insert_or_assign("created_at", utc_now_iso8601());
  if (!model_path.empty()) {
    meta.insert_or_assign("model_path", model_path);
  }
  atomic_write_file(meta_path, meta.to_string());
}

inline void apply_ablation_to_config(eidos_config_t &cfg,
                                     const EidosAblationSpec &abl) {
  cfg.enable_wrapper_contraction = abl.enable_wrapper_contraction;
  cfg.enable_dbscan_clustering = abl.enable_dbscan_clustering;
  cfg.enable_token_lcs = abl.enable_token_lcs;
  cfg.enable_partial_tree_alignment = abl.enable_partial_tree_alignment;
  cfg.enable_minhash_lsh = abl.enable_minhash_lsh;
  cfg.enable_weighted_stm = abl.enable_weighted_stm;
  cfg.enable_landmark_anchoring = abl.enable_landmark_anchoring;
  cfg.enable_context_propagation = abl.enable_context_propagation;
  cfg.enable_apted_alignment = abl.enable_apted_alignment;
  cfg.apted_max_nodes = abl.apted_max_nodes;
  cfg.enable_disjunctive_schemas = abl.enable_disjunctive_schemas;
  cfg.enable_unordered_sibling_alignment =
      abl.enable_unordered_sibling_alignment;
  cfg.enable_robust_locators = abl.enable_robust_locators;
  cfg.enable_bipartite_slot_matching = abl.enable_bipartite_slot_matching;
  cfg.enable_sais_suffix_array = abl.enable_sais_suffix_array;
  cfg.enable_hdbscan_clustering = abl.enable_hdbscan_clustering;
  cfg.enable_multipage_exalg_trinity = abl.enable_multipage_exalg_trinity;
  cfg.enable_cetd_boilerplate_removal = abl.enable_cetd_boilerplate_removal;
}

inline ContextPtr build_context(
    const EidosContextSpec &spec,
    const std::vector<std::string> *cli_overlay_files = nullptr) {
  ContextPtr ctx(eidos_context_create(), ContextDeleter{});
  if (!ctx) {
    throw std::runtime_error("eidos_context_create() failed");
  }
  if (!spec.replace_file.empty()) {
    const std::string json =
        read_file_or_throw(spec.replace_file, "eidos context replace_file");
    if (!eidos_context_load_json(ctx.get(), json.data(), json.size(), false)) {
      throw std::runtime_error("Invalid eidos context JSON in '" +
                               spec.replace_file + "'");
    }
  }
  if (cli_overlay_files != nullptr) {
    for (const auto &path : *cli_overlay_files) {
      const std::string json =
          read_file_or_throw(path, "--eidos-context");
      if (!eidos_context_load_json(ctx.get(), json.data(), json.size(), true)) {
        throw std::runtime_error("Invalid eidos context JSON in '" + path +
                                 "'");
      }
    }
  }
  for (const auto &path : spec.overlay_files) {
    const std::string json =
        read_file_or_throw(path, "eidos context overlay_file");
    if (!eidos_context_load_json(ctx.get(), json.data(), json.size(), true)) {
      throw std::runtime_error("Invalid eidos context JSON in '" + path + "'");
    }
  }
  if (spec.inline_overrides.is_object() && !spec.inline_overrides.empty()) {
    const std::string json = spec.inline_overrides.to_string();
    if (!eidos_context_load_json(ctx.get(), json.data(), json.size(),
                                 spec.merge)) {
      throw std::runtime_error("Invalid inline eidos context overrides JSON");
    }
  }
  return ctx;
}

struct CompiledCss {
  bool canonicalize = false;
  std::vector<std::string> buffers;
  std::vector<const char *> ptrs;
  std::vector<size_t> lens;
#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
  CssStorePtr store;
  eidos_css_config_t config{};
  bool has_config = false;
#endif
};

inline CompiledCss compile_css_spec(const EidosCssSpec &spec) {
  CompiledCss out;
  out.canonicalize = spec.canonicalize;
  for (const auto &path : spec.css_files) {
    out.buffers.push_back(read_file_or_throw(path, "eidos css_file"));
  }
  for (const auto &css : spec.css_inline) {
    out.buffers.push_back(css);
  }
  out.ptrs.reserve(out.buffers.size());
  out.lens.reserve(out.buffers.size());
  for (const auto &buf : out.buffers) {
    out.ptrs.push_back(buf.data());
    out.lens.push_back(buf.size());
  }
#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
  if (!spec.css_store_file.empty()) {
    const std::string store_json =
        read_file_or_throw(spec.css_store_file, "eidos css_store_file");
    out.store = CssStorePtr(
        eidos_css_import_json(store_json.data(), store_json.size()),
        CssStoreDeleter{});
    if (!out.store) {
      throw std::runtime_error("Failed to import eidos CSS store from '" +
                               spec.css_store_file + "'");
    }
  }
  out.config = eidos_css_default_config();
  out.config.min_prop_jaccard = spec.min_prop_jaccard;
  out.config.max_simhash_hamming = spec.max_simhash_hamming;
  out.config.include_inline_styles = spec.include_inline_styles;
  out.config.resolve_local_links = spec.resolve_local_links;
  out.config.base_dir = spec.base_dir.empty() ? nullptr : spec.base_dir.c_str();
  out.config.detect_minified = spec.detect_minified;
  out.has_config = true;
#else
  (void)spec.min_prop_jaccard;
  (void)spec.max_simhash_hamming;
  (void)spec.include_inline_styles;
  (void)spec.resolve_local_links;
  (void)spec.base_dir;
  (void)spec.detect_minified;
#endif
  return out;
}

inline bool is_root_node(Node node, const Document *source_doc) noexcept {
  if (source_doc == nullptr || !source_doc->isValid() || !node.valid()) {
    return false;
  }
  return node.getRaw() == source_doc->getNativeRoot();
}

inline eidos_diag_config_t to_eidos_diag_cfg(const EidosDiagSpec &diag) {
  eidos_diag_config_t cfg = eidos_default_diag_config();
  cfg.min_required_fill_rate = diag.min_required_fill_rate;
  cfg.min_type_conformance = diag.min_type_conformance;
  cfg.max_simhash_hamming = diag.max_simhash_hamming;
  cfg.min_record_count = diag.min_record_count;
  cfg.max_cardinality_drop_ratio = diag.max_cardinality_drop_ratio;
  return cfg;
}

inline eidos_extract_options_t
to_eidos_extract_opts(bool normalize, const std::string &base_url,
                      const CompiledCss &css,
                      const eidos_diag_config_t *diag_cfg,
                      bool bipartite_slots = false) {
  eidos_extract_options_t opts = eidos_default_extract_options();
  opts.normalize_values = normalize;
  opts.base_url = base_url.empty() ? nullptr : base_url.c_str();
  opts.diag_cfg = diag_cfg;
  opts.enable_bipartite_slot_matching = bipartite_slots;
  if (!css.ptrs.empty()) {
    opts.css_buffers = const_cast<const char **>(css.ptrs.data());
    opts.css_lens = css.lens.data();
    opts.css_buffers_count = css.ptrs.size();
  }
#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
  if (css.store) {
    opts.css_store = css.store.get();
  }
  if (css.has_config) {
    opts.css_config = &css.config;
  }
#endif
  return opts;
}

inline void process_exam_gates(const jsoncons::json &diag_json,
                               const EidosDiagSpec &diag_spec,
                               ExecutionContext &ctx) {
  const bool healthy = diag_json.contains("healthy") &&
                       diag_json["healthy"].is_bool() &&
                       diag_json["healthy"].as_bool();
  if (healthy) {
    return;
  }
  if (ctx.metrics != nullptr) {
    ctx.metrics->eidos_gate_failures += 1;
  }
  std::vector<std::string> failed_gates;
  if (diag_json.contains("failed_gates") &&
      diag_json["failed_gates"].is_array()) {
    for (const auto &g : diag_json["failed_gates"].array_range()) {
      const std::string gate = g.as_string();
      failed_gates.push_back(gate);
      if (ctx.metrics != nullptr) {
        if (gate == "container_not_found") {
          ctx.metrics->eidos_container_misses += 1;
        } else if (gate == "structural_simhash_drift" ||
                   gate == "outlier_simhash_drift") {
          ctx.metrics->eidos_simhash_drifts += 1;
        } else if (absl::StartsWith(gate, "required_slot_fill_rate:")) {
          ctx.metrics->eidos_slot_fill_failures += 1;
        } else if (absl::StartsWith(gate, "slot_type_drift:")) {
          ctx.metrics->eidos_slot_type_drifts += 1;
        } else if (gate == "cardinality_drop" || gate == "min_record_count") {
          ctx.metrics->eidos_cardinality_drops += 1;
        }
      }
    }
  }
  if (diag_spec.strict || ctx.strict_eidos) {
    throw std::runtime_error("Eidos exam gate failed: " +
                             absl::StrJoin(failed_gates, ", "));
  }
}

inline void emit_extract_output(const char *raw_json_cstr,
                                const std::string &key, bool include_regions,
                                const EidosDiagSpec &diag_spec,
                                const InsertOptions &opts,
                                std::vector<std::string> &values,
                                jsoncons::json &dict, ExecutionContext &ctx) {
  if (raw_json_cstr == nullptr) {
    throw std::runtime_error("Eidos extraction returned null JSON");
  }
  jsoncons::json parsed = jsoncons::json::parse(raw_json_cstr);
  if (parsed.is_object() && parsed.contains("diagnostics")) {
    const jsoncons::json &diag_json = parsed["diagnostics"];
    process_exam_gates(diag_json, diag_spec, ctx);
    if (!diag_spec.diag_key.empty()) {
      scraper::insert_into_json(dict, diag_spec.diag_key,
                                jsoncons::json(diag_json), opts);
    }
  }

  jsoncons::json output;
  if (include_regions) {
    if (parsed.is_object()) {
      output = std::move(parsed);
      output.erase("diagnostics");
    } else {
      output = std::move(parsed);
    }
  } else {
    if (parsed.is_object() && parsed.contains("records")) {
      output = std::move(parsed["records"]);
    } else if (parsed.is_array()) {
      output = std::move(parsed);
    } else {
      output = jsoncons::json::array();
    }
  }
  xml_helpers::store_step_json(key, std::move(output), opts, values, dict);
}

} // namespace scraper::eidos_bridge
