#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <cstddef>
#include <cstdint>
#include <jsoncons/json.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct eidos_model;

namespace scraper {

class EidosModelCache {
public:
  struct Entry {
    std::shared_ptr<eidos_model> model;
    std::string rules_json;
    std::vector<std::string> warmup_htmls;
    bool frozen = false;
    size_t refit_count = 0;
  };

  std::shared_ptr<Entry> get(const std::string &model_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(model_id);
    return it == entries_.end() ? nullptr : it->second;
  }

  void put(const std::string &model_id, std::shared_ptr<Entry> entry) {
    std::lock_guard<std::mutex> lock(mu_);
    entries_[model_id] = std::move(entry);
  }

  bool erase(const std::string &model_id) {
    std::lock_guard<std::mutex> lock(mu_);
    return entries_.erase(model_id) > 0;
  }

  void clear() {
    std::lock_guard<std::mutex> lock(mu_);
    entries_.clear();
  }

  size_t size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return entries_.size();
  }

private:
  mutable std::mutex mu_;
  std::unordered_map<std::string, std::shared_ptr<Entry>> entries_;
};

struct EidosContextSpec {
  std::vector<std::string> overlay_files;
  std::string replace_file;
  jsoncons::json inline_overrides = jsoncons::json::null();
  bool merge = true;
};

struct EidosDiagSpec {
  bool enabled = false;
  bool strict = false;
  std::string diag_key;
  float min_required_fill_rate = 0.90f;
  float min_type_conformance = 0.80f;
  uint8_t max_simhash_hamming = 0;
  uint32_t min_record_count = 1;
  float max_cardinality_drop_ratio = 0.0f;
};

struct EidosCssSpec {
  bool canonicalize = false;
  std::vector<std::string> css_files;
  std::vector<std::string> css_inline;
  std::string css_store_file;
  float min_prop_jaccard = 0.75f;
  uint8_t max_simhash_hamming = 14;
  bool include_inline_styles = true;
  bool resolve_local_links = false;
  std::string base_dir;
  bool detect_minified = true;
};

struct EidosAblationSpec {
  bool enable_wrapper_contraction = true;
  bool enable_dbscan_clustering = true;
  bool enable_token_lcs = true;
  bool enable_partial_tree_alignment = true;
  bool enable_minhash_lsh = true;
  bool enable_weighted_stm = true;
  bool enable_landmark_anchoring = true;
  bool enable_context_propagation = true;
  // v0.1.2 algorithm flags
  bool enable_apted_alignment = false;
  uint32_t apted_max_nodes = 512;
  bool enable_disjunctive_schemas = false;
  bool enable_unordered_sibling_alignment = false;
  bool enable_robust_locators = false;
  bool enable_bipartite_slot_matching = false;
  bool enable_sais_suffix_array = false;
  bool enable_hdbscan_clustering = false;
  bool enable_multipage_exalg_trinity = false;
  bool enable_cetd_boilerplate_removal = false;
};

struct EidosExtractSpec {
  std::string model;
  std::string model_path;
  std::string key;
  bool normalize = false;
  std::string base_url;
  bool include_regions = false;
  bool bipartite_slots = false;
  jsoncons::json bind = jsoncons::json::null();
  EidosDiagSpec diag;
  EidosCssSpec css;
};

struct EidosFitSpec {
  std::string key;
  std::string mode = "auto";
  uint32_t top_k = 1;
  float similarity = 0.65f;
  uint8_t simhash_hamming = 12;
  float min_entropy = 0.05f;
  bool ignore_hashed_classes = true;
  bool keep_all_attrs = false;
  bool iterative_full_page = false;
  bool dedup_mirror_attrs = true;
  std::vector<std::string> wanted_seeds;
  std::map<std::string, std::vector<std::string>> labeled_seeds;
  jsoncons::json bind = jsoncons::json::null();
  bool normalize = false;
  std::string base_url;
  bool include_regions = false;
  bool bipartite_slots = false;
  std::string save_model_key;
  std::string model_path;
  std::string model_meta_path;
  EidosContextSpec context;
  EidosDiagSpec diag;
  EidosCssSpec css;
  EidosAblationSpec ablation;
};

struct EidosAutoSpec {
  std::string model_id;
  std::string model_path;
  std::string model_meta_path;
  std::string key;
  std::string mode = "auto";
  uint32_t top_k = 1;
  float similarity = 0.65f;
  uint8_t simhash_hamming = 12;
  float min_entropy = 0.05f;
  bool ignore_hashed_classes = true;
  bool keep_all_attrs = false;
  bool iterative_full_page = false;
  bool dedup_mirror_attrs = true;
  std::vector<std::string> wanted_seeds;
  std::map<std::string, std::vector<std::string>> labeled_seeds;
  jsoncons::json bind = jsoncons::json::null();
  bool normalize = false;
  std::string base_url;
  bool include_regions = false;
  bool bipartite_slots = false;
  bool refit_on_drift = true;
  uint32_t max_refits = 3;
  uint32_t warmup_docs = 1;
  std::string save_model_key;
  EidosContextSpec context;
  EidosDiagSpec diag;
  EidosCssSpec css;
  EidosAblationSpec ablation;
};

struct EidosDistillSpec {
  std::string key;
  std::string format = "html";
  uint32_t top_k = 3;
  uint32_t max_instances = 2;
  uint32_t max_text = 120;
  size_t max_bytes = 16384;
  bool ignore_hashed_classes = true;
  bool cetd = false;
  EidosContextSpec context;
  EidosCssSpec css;
};

struct EidosInspectSpec {
  std::string model;
  std::string model_id;
  std::string model_path;
  std::string key;
  bool normalize = false;
  std::string base_url;
  bool bipartite_slots = false;
  EidosCssSpec css;
};

class EidosExtractStep final : public ContextAwareStep {
public:
  struct Impl;

  explicit EidosExtractStep(EidosExtractSpec spec, InsertOptions opts = {});

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::shared_ptr<const Impl> impl_;
};

class EidosFitStep final : public ContextAwareStep {
public:
  struct Impl;

  explicit EidosFitStep(EidosFitSpec spec, InsertOptions opts = {});

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::shared_ptr<const Impl> impl_;
};

class EidosAutoStep final : public ContextAwareStep {
public:
  struct Impl;

  explicit EidosAutoStep(EidosAutoSpec spec, InsertOptions opts = {});

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::shared_ptr<const Impl> impl_;
};

class EidosDistillStep final : public ContextAwareStep {
public:
  struct Impl;

  explicit EidosDistillStep(EidosDistillSpec spec, InsertOptions opts = {});

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::shared_ptr<const Impl> impl_;
};

class EidosInspectStep final : public ContextAwareStep {
public:
  struct Impl;

  explicit EidosInspectStep(EidosInspectSpec spec, InsertOptions opts = {});

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::shared_ptr<const Impl> impl_;
};

namespace eidos_api {

std::string fit_documents(const std::vector<std::string> &html_docs,
                          const EidosFitSpec &spec);
std::string export_xsel2_spec(const std::string &model_json_or_path);
std::string export_schema(const std::string &model_json_or_path,
                          const std::string &format = "json_schema");
std::string emit_template(const std::string &model_json_or_path,
                          const std::string &dialect = "jinja2");
std::string inspect_html(const std::string &model_json_or_path,
                         const std::string &html, bool normalize = false,
                         const std::string &base_url = "",
                         bool bipartite_slots = false,
                         const EidosCssSpec &css = {});

} // namespace eidos_api

} // namespace scraper
