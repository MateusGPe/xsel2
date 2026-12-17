#include "scraper/steps/eidos_steps.hpp"
#include "scraper/steps/eidos_support.hpp"
#include <absl/strings/ascii.h>
#include <stdexcept>
#include <utility>

namespace scraper {

namespace {

eidos_fit_mode_t parse_fit_mode(std::string_view mode) {
  const std::string lower = absl::AsciiStrToLower(mode);
  if (lower.empty() || lower == "auto") {
    return EIDOS_FIT_MODE_AUTO;
  }
  if (lower == "list") {
    return EIDOS_FIT_MODE_LIST;
  }
  if (lower == "page") {
    return EIDOS_FIT_MODE_PAGE;
  }
  if (lower == "hybrid") {
    return EIDOS_FIT_MODE_HYBRID;
  }
  throw std::runtime_error("eidos_fit: invalid mode '" + std::string(mode) +
                           "' (expected auto, list, page, or hybrid)");
}

eidos_distill_format_t parse_distill_format(std::string_view fmt) {
  const std::string lower = absl::AsciiStrToLower(fmt);
  if (lower.empty() || lower == "html") {
    return EIDOS_DISTILL_HTML;
  }
  if (lower == "json") {
    return EIDOS_DISTILL_JSON;
  }
  if (lower == "overlay_html" || lower == "overlay") {
    return EIDOS_DISTILL_OVERLAY_HTML;
  }
  throw std::runtime_error("eidos_distill: invalid format '" +
                           std::string(fmt) +
                           "' (expected html, json, or overlay_html)");
}

eidos_bridge::ModelPtr apply_bind_if_present(eidos_bridge::ModelPtr model,
                                             const jsoncons::json &bind) {
  if (!bind.is_object() || bind.empty()) {
    return model;
  }
  const std::string mapping_json = bind.to_string();
  eidos_bridge::ModelPtr bound(
      eidos_bind_slots(model.get(), mapping_json.data(), mapping_json.size()),
      eidos_bridge::ModelDeleter{});
  if (!bound) {
    throw std::runtime_error("eidos_bind_slots() failed for bind mapping");
  }
  return bound;
}

bool has_context_spec(const EidosContextSpec &spec) noexcept {
  return !spec.replace_file.empty() || !spec.overlay_files.empty() ||
         (spec.inline_overrides.is_object() && !spec.inline_overrides.empty());
}

} // namespace

// ── EidosExtractStep ─────────────────────────────────────────────────────────

struct EidosExtractStep::Impl {
  EidosExtractSpec spec;
  InsertOptions opts;
  eidos_bridge::ModelPtr model;
  eidos_bridge::CompiledCss css;

  Impl(EidosExtractSpec s, InsertOptions o)
      : spec(std::move(s)), opts(o) {
    const std::string rules_json =
        eidos_bridge::load_json_or_file(spec.model, "eidos_extract model");
    model = eidos_bridge::ModelPtr(
        eidos_load_rules_json(rules_json.data(), rules_json.size()),
        eidos_bridge::ModelDeleter{});
    if (!model) {
      throw std::runtime_error(
          "eidos_extract: eidos_load_rules_json() failed to load model");
    }
    model = apply_bind_if_present(std::move(model), spec.bind);
    css = eidos_bridge::compile_css_spec(spec.css);
  }
};

EidosExtractStep::EidosExtractStep(EidosExtractSpec spec, InsertOptions opts)
    : impl_(std::make_shared<const Impl>(std::move(spec), opts)) {}

void EidosExtractStep::apply(Node node, std::vector<std::string> &values,
                             jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  if (ctx.metrics != nullptr) {
    ctx.metrics->eidos_extract_attempts += 1;
  }

  const auto &spec = impl_->spec;
  const bool use_diag = spec.diag.enabled || spec.diag.strict ||
                        !spec.diag.diag_key.empty() || ctx.strict_eidos;
  const eidos_diag_config_t diag_cfg = eidos_bridge::to_eidos_diag_cfg(spec.diag);
  const eidos_extract_options_t ext_opts = eidos_bridge::to_eidos_extract_opts(
      spec.normalize, spec.base_url, impl_->css, use_diag ? &diag_cfg : nullptr);

  eidos_bridge::CStrPtr raw;
  if (eidos_bridge::is_root_node(node, ctx.source_doc)) {
    eidos::LxqDocumentRef doc_ref(*ctx.source_doc);
    raw.reset(use_diag
                  ? eidos_extract_tree_with_diag_options(impl_->model.get(),
                                                         doc_ref, &ext_opts)
                  : eidos_extract_tree_with_options(impl_->model.get(), doc_ref,
                                                    &ext_opts));
  } else {
    const std::string html = node.OuterHtml().value_or(std::string{});
    raw.reset(use_diag ? eidos_extract_html_with_diag_options(
                             impl_->model.get(), html.data(), html.size(),
                             &ext_opts)
                       : eidos_extract_html_with_options(
                             impl_->model.get(), html.data(), html.size(),
                             &ext_opts));
  }

  eidos_bridge::emit_extract_output(raw.get(), spec.key, spec.include_regions,
                                    spec.diag, impl_->opts, values, dict, ctx);
}

// ── EidosFitStep ─────────────────────────────────────────────────────────────

struct EidosFitStep::Impl {
  EidosFitSpec spec;
  InsertOptions opts;
  eidos_fit_mode_t fit_mode = EIDOS_FIT_MODE_AUTO;
  eidos_bridge::ContextPtr base_context;
  eidos_bridge::CompiledCss css;
  std::vector<const char *> wanted_seed_ptrs;
  std::vector<std::vector<const char *>> labeled_value_ptrs;
  std::vector<eidos_labeled_seed_t> labeled_seed_structs;

  Impl(EidosFitSpec s, InsertOptions o)
      : spec(std::move(s)), opts(o), fit_mode(parse_fit_mode(spec.mode)) {
    if (has_context_spec(spec.context)) {
      base_context = eidos_bridge::build_context(spec.context);
    }
    css = eidos_bridge::compile_css_spec(spec.css);

    wanted_seed_ptrs.reserve(spec.wanted_seeds.size());
    for (const auto &seed : spec.wanted_seeds) {
      wanted_seed_ptrs.push_back(seed.c_str());
    }

    labeled_value_ptrs.reserve(spec.labeled_seeds.size());
    labeled_seed_structs.reserve(spec.labeled_seeds.size());
    for (const auto &[slot_name, vals] : spec.labeled_seeds) {
      std::vector<const char *> ptrs;
      ptrs.reserve(vals.size());
      for (const auto &v : vals) {
        ptrs.push_back(v.c_str());
      }
      labeled_value_ptrs.push_back(std::move(ptrs));
      eidos_labeled_seed_t ls{};
      ls.slot_name = slot_name.c_str();
      ls.values = labeled_value_ptrs.back().data();
      ls.values_count = labeled_value_ptrs.back().size();
      labeled_seed_structs.push_back(ls);
    }
  }
};

EidosFitStep::EidosFitStep(EidosFitSpec spec, InsertOptions opts)
    : impl_(std::make_shared<const Impl>(std::move(spec), opts)) {}

void EidosFitStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  if (ctx.metrics != nullptr) {
    ctx.metrics->eidos_fit_attempts += 1;
  }

  const auto &spec = impl_->spec;
  eidos_bridge::ContextPtr runtime_ctx = impl_->base_context;
  if (ctx.eidos_context_files != nullptr &&
      !ctx.eidos_context_files->empty()) {
    runtime_ctx =
        eidos_bridge::build_context(spec.context, ctx.eidos_context_files);
  }

  eidos_config_t cfg = eidos_default_config();
  cfg.similarity_threshold = spec.similarity;
  cfg.simhash_max_hamming = spec.simhash_hamming;
  cfg.ignore_hashed_classes = spec.ignore_hashed_classes;
  cfg.min_slot_entropy = spec.min_entropy;
  cfg.wanted_seeds =
      impl_->wanted_seed_ptrs.empty()
          ? nullptr
          : const_cast<const char **>(impl_->wanted_seed_ptrs.data());
  cfg.wanted_seeds_count = impl_->wanted_seed_ptrs.size();
  cfg.labeled_seeds = impl_->labeled_seed_structs.empty()
                          ? nullptr
                          : impl_->labeled_seed_structs.data();
  cfg.labeled_seeds_count = impl_->labeled_seed_structs.size();
  cfg.enable_wrapper_contraction = spec.ablation.enable_wrapper_contraction;
  cfg.enable_dbscan_clustering = spec.ablation.enable_dbscan_clustering;
  cfg.enable_token_lcs = spec.ablation.enable_token_lcs;
  cfg.enable_partial_tree_alignment =
      spec.ablation.enable_partial_tree_alignment;
  cfg.enable_minhash_lsh = spec.ablation.enable_minhash_lsh;
  cfg.enable_weighted_stm = spec.ablation.enable_weighted_stm;
  cfg.enable_landmark_anchoring = spec.ablation.enable_landmark_anchoring;
  cfg.enable_context_propagation = spec.ablation.enable_context_propagation;
  cfg.fit_mode = impl_->fit_mode;
  cfg.top_k_regions = spec.top_k;
  cfg.keep_all_attrs = spec.keep_all_attrs;
  cfg.context = runtime_ctx ? runtime_ctx.get() : nullptr;
  cfg.enable_iterative_full_page = spec.iterative_full_page;
  cfg.deduplicate_text_mirror_attrs = spec.dedup_mirror_attrs;
  cfg.enable_css_canonicalization = impl_->css.canonicalize;
  if (!impl_->css.ptrs.empty()) {
    cfg.css_buffers = const_cast<const char **>(impl_->css.ptrs.data());
    cfg.css_lens = impl_->css.lens.data();
    cfg.css_buffers_count = impl_->css.ptrs.size();
  }
#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
  if (impl_->css.store) {
    cfg.css_store = impl_->css.store.get();
  }
  if (impl_->css.has_config) {
    cfg.css_config = &impl_->css.config;
  }
#endif

  const bool root_mode = eidos_bridge::is_root_node(node, ctx.source_doc);
  std::string html;
  eidos_bridge::ModelPtr model;
  if (root_mode) {
    eidos::LxqDocumentRef doc_ref(*ctx.source_doc);
    const lq_document_t *doc_ptr = doc_ref.get();
    model = eidos_bridge::ModelPtr(eidos_fit_trees(&doc_ptr, 1, &cfg),
                                   eidos_bridge::ModelDeleter{});
  } else {
    html = node.OuterHtml().value_or(std::string{});
    const char *html_ptr = html.data();
    const size_t html_len = html.size();
    model = eidos_bridge::ModelPtr(
        eidos_fit_html(&html_ptr, &html_len, 1, &cfg),
        eidos_bridge::ModelDeleter{});
  }

  if (!model) {
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_fit_failures += 1;
    }
    throw std::runtime_error("eidos_fit: failed to induce model from document");
  }

  model = apply_bind_if_present(std::move(model), spec.bind);

  if (!spec.save_model_key.empty()) {
    eidos_bridge::CStrPtr rules_cstr(eidos_save_rules_json(model.get()));
    if (rules_cstr) {
      scraper::insert_into_json(
          dict, spec.save_model_key,
          jsoncons::json::parse(rules_cstr.get()), impl_->opts);
    }
  }

  const bool use_diag = spec.diag.enabled || spec.diag.strict ||
                        !spec.diag.diag_key.empty() || ctx.strict_eidos;
  const eidos_diag_config_t diag_cfg = eidos_bridge::to_eidos_diag_cfg(spec.diag);
  const eidos_extract_options_t ext_opts = eidos_bridge::to_eidos_extract_opts(
      spec.normalize, spec.base_url, impl_->css, use_diag ? &diag_cfg : nullptr);

  eidos_bridge::CStrPtr raw;
  if (root_mode) {
    eidos::LxqDocumentRef doc_ref(*ctx.source_doc);
    raw.reset(use_diag
                  ? eidos_extract_tree_with_diag_options(model.get(), doc_ref,
                                                         &ext_opts)
                  : eidos_extract_tree_with_options(model.get(), doc_ref,
                                                    &ext_opts));
  } else {
    raw.reset(use_diag ? eidos_extract_html_with_diag_options(
                             model.get(), html.data(), html.size(), &ext_opts)
                       : eidos_extract_html_with_options(
                             model.get(), html.data(), html.size(), &ext_opts));
  }

  eidos_bridge::emit_extract_output(raw.get(), spec.key, spec.include_regions,
                                    spec.diag, impl_->opts, values, dict, ctx);
}

// ── EidosDistillStep ─────────────────────────────────────────────────────────

struct EidosDistillStep::Impl {
  EidosDistillSpec spec;
  InsertOptions opts;
  eidos_distill_format_t format = EIDOS_DISTILL_HTML;
  eidos_bridge::ContextPtr base_context;
  eidos_bridge::CompiledCss css;

  Impl(EidosDistillSpec s, InsertOptions o)
      : spec(std::move(s)), opts(o),
        format(parse_distill_format(spec.format)) {
    if (has_context_spec(spec.context)) {
      base_context = eidos_bridge::build_context(spec.context);
    }
    css = eidos_bridge::compile_css_spec(spec.css);
  }
};

EidosDistillStep::EidosDistillStep(EidosDistillSpec spec, InsertOptions opts)
    : impl_(std::make_shared<const Impl>(std::move(spec), opts)) {}

void EidosDistillStep::apply(Node node, std::vector<std::string> &values,
                             jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  if (ctx.metrics != nullptr) {
    ctx.metrics->eidos_distill_attempts += 1;
  }

  const auto &spec = impl_->spec;
  eidos_bridge::ContextPtr runtime_ctx = impl_->base_context;
  if (ctx.eidos_context_files != nullptr &&
      !ctx.eidos_context_files->empty()) {
    runtime_ctx =
        eidos_bridge::build_context(spec.context, ctx.eidos_context_files);
  }

  eidos_distill_config_t cfg = eidos_default_distill_config();
  cfg.top_k_containers = spec.top_k;
  cfg.max_instances_per_container = spec.max_instances;
  cfg.max_text_chars = spec.max_text;
  cfg.max_output_bytes = spec.max_bytes;
  cfg.ignore_hashed_classes = spec.ignore_hashed_classes;
  cfg.format = impl_->format;
  cfg.context = runtime_ctx ? runtime_ctx.get() : nullptr;
  cfg.enable_css_canonicalization = impl_->css.canonicalize;
  if (!impl_->css.ptrs.empty()) {
    cfg.css_buffers = const_cast<const char **>(impl_->css.ptrs.data());
    cfg.css_lens = impl_->css.lens.data();
    cfg.css_buffers_count = impl_->css.ptrs.size();
  }
#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
  if (impl_->css.store) {
    cfg.css_store = impl_->css.store.get();
  }
  if (impl_->css.has_config) {
    cfg.css_config = &impl_->css.config;
  }
#endif

  eidos_bridge::CStrPtr raw;
  if (eidos_bridge::is_root_node(node, ctx.source_doc)) {
    eidos::LxqDocumentRef doc_ref(*ctx.source_doc);
    raw.reset(eidos_distill_tree(doc_ref, &cfg));
  } else {
    const std::string html = node.OuterHtml().value_or(std::string{});
    raw.reset(eidos_distill_html(html.data(), html.size(), &cfg));
  }

  if (!raw) {
    throw std::runtime_error("eidos_distill() returned null");
  }

  if (impl_->format == EIDOS_DISTILL_JSON) {
    jsoncons::json parsed = jsoncons::json::parse(raw.get());
    xml_helpers::store_step_json(spec.key, std::move(parsed), impl_->opts,
                                 values, dict);
  } else if (!spec.key.empty()) {
    scraper::insert_into_json(dict, spec.key, jsoncons::json(raw.get()),
                              impl_->opts);
    values.clear();
  } else {
    values.emplace_back(raw.get());
  }
}

} // namespace scraper
