#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <cstddef>
#include <cstdint>
#include <jsoncons/json.hpp>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace scraper {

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
};

struct EidosExtractSpec {
  std::string model;
  std::string key;
  bool normalize = false;
  std::string base_url;
  bool include_regions = false;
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
  EidosContextSpec context;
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

} // namespace scraper
