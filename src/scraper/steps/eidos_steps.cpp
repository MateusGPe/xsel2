#include "scraper/steps/eidos_steps.hpp"
#include "scraper/steps/eidos_support.hpp"
#include <absl/strings/ascii.h>
#include <atomic>
#include <filesystem>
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

eidos_schema_format_t parse_schema_format(std::string_view fmt) {
  const std::string lower = absl::AsciiStrToLower(fmt);
  if (lower.empty() || lower == "json_schema" || lower == "jsonschema") {
    return EIDOS_SCHEMA_JSON_SCHEMA;
  }
  if (lower == "pydantic") {
    return EIDOS_SCHEMA_PYDANTIC;
  }
  if (lower == "typescript" || lower == "ts") {
    return EIDOS_SCHEMA_TYPESCRIPT;
  }
  throw std::runtime_error(
      "eidos export_schema: invalid format '" + std::string(fmt) +
      "' (expected json_schema, pydantic, or typescript)");
}

eidos_template_dialect_t parse_template_dialect(std::string_view dialect) {
  const std::string lower = absl::AsciiStrToLower(dialect);
  if (lower.empty() || lower == "jinja2" || lower == "jinja") {
    return EIDOS_TEMPLATE_JINJA2;
  }
  if (lower == "mustache") {
    return EIDOS_TEMPLATE_MUSTACHE;
  }
  throw std::runtime_error("eidos emit_template: invalid dialect '" +
                           std::string(dialect) +
                           "' (expected jinja2 or mustache)");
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

eidos_bridge::ModelPtr load_model_from_spec(const std::string &inline_or_file,
                                            const std::string &model_path,
                                            std::string_view label,
                                            const jsoncons::json &bind,
                                            bool *loaded_from_path = nullptr) {
  const std::string &source =
      !inline_or_file.empty() ? inline_or_file : model_path;
  if (loaded_from_path != nullptr) {
    *loaded_from_path = inline_or_file.empty() && !model_path.empty();
  }
  const std::string rules_json =
      eidos_bridge::load_json_or_file(source, label);
  eidos_bridge::ModelPtr model(
      eidos_load_rules_json(rules_json.data(), rules_json.size()),
      eidos_bridge::ModelDeleter{});
  if (!model) {
    throw std::runtime_error(std::string(label) +
                             ": eidos_load_rules_json() failed to load model");
  }
  return apply_bind_if_present(std::move(model), bind);
}

bool has_context_spec(const EidosContextSpec &spec) noexcept {
  return !spec.replace_file.empty() || !spec.overlay_files.empty() ||
         (spec.inline_overrides.is_object() && !spec.inline_overrides.empty());
}

struct SeedPointers {
  std::vector<const char *> wanted_seed_ptrs;
  std::vector<std::vector<const char *>> labeled_value_ptrs;
  std::vector<eidos_labeled_seed_t> labeled_seed_structs;

  void build(const std::vector<std::string> &wanted_seeds,
             const std::map<std::string, std::vector<std::string>>
                 &labeled_seeds) {
    wanted_seed_ptrs.reserve(wanted_seeds.size());
    for (const auto &seed : wanted_seeds) {
      wanted_seed_ptrs.push_back(seed.c_str());
    }
    labeled_value_ptrs.reserve(labeled_seeds.size());
    labeled_seed_structs.reserve(labeled_seeds.size());
    for (const auto &[slot_name, vals] : labeled_seeds) {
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

template <typename SpecT>
eidos_config_t build_fit_config(const SpecT &spec, eidos_fit_mode_t fit_mode,
                                const SeedPointers &seeds,
                                const eidos_bridge::ContextPtr &runtime_ctx,
                                const eidos_bridge::CompiledCss &css) {
  eidos_config_t cfg = eidos_default_config();
  cfg.similarity_threshold = spec.similarity;
  cfg.simhash_max_hamming = spec.simhash_hamming;
  cfg.ignore_hashed_classes = spec.ignore_hashed_classes;
  cfg.min_slot_entropy = spec.min_entropy;
  cfg.wanted_seeds = seeds.wanted_seed_ptrs.empty()
                         ? nullptr
                         : const_cast<const char **>(
                               seeds.wanted_seed_ptrs.data());
  cfg.wanted_seeds_count = seeds.wanted_seed_ptrs.size();
  cfg.labeled_seeds = seeds.labeled_seed_structs.empty()
                          ? nullptr
                          : seeds.labeled_seed_structs.data();
  cfg.labeled_seeds_count = seeds.labeled_seed_structs.size();
  eidos_bridge::apply_ablation_to_config(cfg, spec.ablation);
  cfg.fit_mode = fit_mode;
  cfg.top_k_regions = spec.top_k;
  cfg.keep_all_attrs = spec.keep_all_attrs;
  cfg.context = runtime_ctx ? runtime_ctx.get() : nullptr;
  cfg.enable_iterative_full_page = spec.iterative_full_page;
  cfg.deduplicate_text_mirror_attrs = spec.dedup_mirror_attrs;
  cfg.enable_css_canonicalization = css.canonicalize;
  if (!css.ptrs.empty()) {
    cfg.css_buffers = const_cast<const char **>(css.ptrs.data());
    cfg.css_lens = css.lens.data();
    cfg.css_buffers_count = css.ptrs.size();
  }
#if defined(EIDOS_HAS_CSS_SIGNATURES) && EIDOS_HAS_CSS_SIGNATURES
  if (css.store) {
    cfg.css_store = css.store.get();
  }
  if (css.has_config) {
    cfg.css_config = &css.config;
  }
#endif
  return cfg;
}

std::string serialize_and_persist_model(const eidos_bridge::ModelPtr &model,
                                        const std::string &save_model_key,
                                        const std::string &model_path,
                                        const std::string &model_meta_path,
                                        const std::string &fit_mode,
                                        size_t doc_count,
                                        const InsertOptions &opts,
                                        jsoncons::json &dict,
                                        ExecutionContext &ctx) {
  const bool need_rules = !save_model_key.empty() || !model_path.empty();
  if (!need_rules) {
    return {};
  }
  eidos_bridge::CStrPtr rules_cstr(eidos_save_rules_json(model.get()));
  if (!rules_cstr) {
    throw std::runtime_error("eidos_save_rules_json() returned null");
  }
  std::string rules_str(rules_cstr.get());
  if (!save_model_key.empty()) {
    scraper::insert_into_json(dict, save_model_key,
                              jsoncons::json::parse(rules_str), opts);
  }
  if (!model_path.empty()) {
    eidos_bridge::atomic_write_file(model_path, rules_str);
    eidos_bridge::write_model_meta_sidecar(model_meta_path, fit_mode, doc_count,
                                           model_path);
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_model_saves += 1;
    }
  }
  return rules_str;
}

bool is_diag_healthy(const jsoncons::json &parsed) noexcept {
  if (!parsed.is_object() || !parsed.contains("diagnostics")) {
    return true;
  }
  const jsoncons::json &d = parsed["diagnostics"];
  return d.contains("healthy") && d["healthy"].is_bool() &&
         d["healthy"].as_bool();
}

std::string auto_step_fallback_id() {
  static std::atomic<uint64_t> counter{0};
  return "__eidos_auto_" + std::to_string(counter.fetch_add(1));
}

} // namespace

// ── EidosExtractStep ─────────────────────────────────────────────────────────

struct EidosExtractStep::Impl {
  EidosExtractSpec spec;
  InsertOptions opts;
  eidos_bridge::ModelPtr model;
  bool loaded_from_path = false;
  eidos_bridge::CompiledCss css;

  Impl(EidosExtractSpec s, InsertOptions o) : spec(std::move(s)), opts(o) {
    model = load_model_from_spec(spec.model, spec.model_path,
                                 "eidos_extract model", spec.bind,
                                 &loaded_from_path);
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
    if (impl_->loaded_from_path) {
      ctx.metrics->eidos_model_loads += 1;
    }
  }

  const auto &spec = impl_->spec;
  const bool use_diag = spec.diag.enabled || spec.diag.strict ||
                        !spec.diag.diag_key.empty() || ctx.strict_eidos;
  const eidos_diag_config_t diag_cfg =
      eidos_bridge::to_eidos_diag_cfg(spec.diag);
  const eidos_extract_options_t ext_opts = eidos_bridge::to_eidos_extract_opts(
      spec.normalize, spec.base_url, impl_->css, use_diag ? &diag_cfg : nullptr,
      spec.bipartite_slots);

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
  SeedPointers seeds;

  Impl(EidosFitSpec s, InsertOptions o)
      : spec(std::move(s)), opts(o), fit_mode(parse_fit_mode(spec.mode)) {
    if (has_context_spec(spec.context)) {
      base_context = eidos_bridge::build_context(spec.context);
    }
    css = eidos_bridge::compile_css_spec(spec.css);
    seeds.build(spec.wanted_seeds, spec.labeled_seeds);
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

  const eidos_config_t cfg = build_fit_config(
      spec, impl_->fit_mode, impl_->seeds, runtime_ctx, impl_->css);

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

  serialize_and_persist_model(model, spec.save_model_key, spec.model_path,
                              spec.model_meta_path, spec.mode, 1, impl_->opts,
                              dict, ctx);

  const bool use_diag = spec.diag.enabled || spec.diag.strict ||
                        !spec.diag.diag_key.empty() || ctx.strict_eidos;
  const eidos_diag_config_t diag_cfg =
      eidos_bridge::to_eidos_diag_cfg(spec.diag);
  const eidos_extract_options_t ext_opts = eidos_bridge::to_eidos_extract_opts(
      spec.normalize, spec.base_url, impl_->css, use_diag ? &diag_cfg : nullptr,
      spec.bipartite_slots);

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

// ── EidosAutoStep ────────────────────────────────────────────────────────────

struct EidosAutoStep::Impl {
  EidosAutoSpec spec;
  std::string cache_key;
  InsertOptions opts;
  eidos_fit_mode_t fit_mode = EIDOS_FIT_MODE_AUTO;
  eidos_bridge::ContextPtr base_context;
  eidos_bridge::CompiledCss css;
  SeedPointers seeds;
  mutable std::mutex fit_mu;
  mutable EidosModelCache fallback_cache;

  Impl(EidosAutoSpec s, InsertOptions o)
      : spec(std::move(s)),
        cache_key(spec.model_id.empty() ? auto_step_fallback_id()
                                        : spec.model_id),
        opts(o), fit_mode(parse_fit_mode(spec.mode)) {
    if (has_context_spec(spec.context)) {
      base_context = eidos_bridge::build_context(spec.context);
    }
    css = eidos_bridge::compile_css_spec(spec.css);
    seeds.build(spec.wanted_seeds, spec.labeled_seeds);
  }
};

EidosAutoStep::EidosAutoStep(EidosAutoSpec spec, InsertOptions opts)
    : impl_(std::make_shared<const Impl>(std::move(spec), opts)) {}

void EidosAutoStep::apply(Node node, std::vector<std::string> &values,
                          jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }

  const auto &spec = impl_->spec;
  EidosModelCache *cache =
      ctx.eidos_model_cache != nullptr
          ? static_cast<EidosModelCache *>(ctx.eidos_model_cache)
          : &impl_->fallback_cache;

  const bool root_mode = eidos_bridge::is_root_node(node, ctx.source_doc);
  std::string node_html;
  auto ensure_html = [&]() -> const std::string & {
    if (node_html.empty()) {
      node_html = node.OuterHtml().value_or(std::string{});
    }
    return node_html;
  };

  eidos_bridge::ContextPtr runtime_ctx = impl_->base_context;
  if (ctx.eidos_context_files != nullptr &&
      !ctx.eidos_context_files->empty()) {
    runtime_ctx =
        eidos_bridge::build_context(spec.context, ctx.eidos_context_files);
  }

  const eidos_diag_config_t diag_cfg =
      eidos_bridge::to_eidos_diag_cfg(spec.diag);
  const eidos_extract_options_t ext_opts = eidos_bridge::to_eidos_extract_opts(
      spec.normalize, spec.base_url, impl_->css, &diag_cfg,
      spec.bipartite_slots);

  auto run_extract = [&](const eidos_bridge::ModelPtr &m) -> eidos_bridge::CStrPtr {
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_extract_attempts += 1;
    }
    if (root_mode) {
      eidos::LxqDocumentRef doc_ref(*ctx.source_doc);
      return eidos_bridge::CStrPtr(
          eidos_extract_tree_with_diag_options(m.get(), doc_ref, &ext_opts));
    }
    const std::string &h = ensure_html();
    return eidos_bridge::CStrPtr(eidos_extract_html_with_diag_options(
        m.get(), h.data(), h.size(), &ext_opts));
  };

  auto run_fit_single = [&]() -> eidos_bridge::ModelPtr {
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_fit_attempts += 1;
    }
    const eidos_config_t cfg = build_fit_config(
        spec, impl_->fit_mode, impl_->seeds, runtime_ctx, impl_->css);
    eidos_bridge::ModelPtr m;
    if (root_mode) {
      eidos::LxqDocumentRef doc_ref(*ctx.source_doc);
      const lq_document_t *doc_ptr = doc_ref.get();
      m = eidos_bridge::ModelPtr(eidos_fit_trees(&doc_ptr, 1, &cfg),
                                 eidos_bridge::ModelDeleter{});
    } else {
      const std::string &h = ensure_html();
      const char *hp = h.data();
      const size_t hl = h.size();
      m = eidos_bridge::ModelPtr(eidos_fit_html(&hp, &hl, 1, &cfg),
                                 eidos_bridge::ModelDeleter{});
    }
    if (!m) {
      return nullptr;
    }
    return apply_bind_if_present(std::move(m), spec.bind);
  };

  auto run_fit_batch =
      [&](const std::vector<std::string> &htmls) -> eidos_bridge::ModelPtr {
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_fit_attempts += 1;
    }
    const eidos_config_t cfg = build_fit_config(
        spec, impl_->fit_mode, impl_->seeds, runtime_ctx, impl_->css);
    std::vector<const char *> ptrs;
    std::vector<size_t> lens;
    ptrs.reserve(htmls.size());
    lens.reserve(htmls.size());
    for (const auto &h : htmls) {
      ptrs.push_back(h.data());
      lens.push_back(h.size());
    }
    eidos_bridge::ModelPtr m(
        eidos_fit_html(ptrs.data(), lens.data(), ptrs.size(), &cfg),
        eidos_bridge::ModelDeleter{});
    if (!m) {
      return nullptr;
    }
    return apply_bind_if_present(std::move(m), spec.bind);
  };

  auto entry = cache->get(impl_->cache_key);
  if (entry && entry->model && entry->frozen) {
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_cache_hits += 1;
    }
    eidos_bridge::CStrPtr raw = run_extract(entry->model);
    if (!raw) {
      throw std::runtime_error("eidos_auto: extraction returned null JSON");
    }
    jsoncons::json parsed = jsoncons::json::parse(raw.get());
    if (is_diag_healthy(parsed)) {
      if (!spec.save_model_key.empty() && !entry->rules_json.empty()) {
        scraper::insert_into_json(dict, spec.save_model_key,
                                  jsoncons::json::parse(entry->rules_json),
                                  impl_->opts);
      }
      eidos_bridge::emit_extract_output(raw.get(), spec.key,
                                        spec.include_regions, spec.diag,
                                        impl_->opts, values, dict, ctx);
      return;
    }

    // Drift detected — try refit under mutex if enabled and within budget
    if (spec.refit_on_drift && entry->refit_count < spec.max_refits) {
      std::lock_guard<std::mutex> lock(impl_->fit_mu);
      eidos_bridge::ModelPtr candidate = run_fit_single();
      if (candidate) {
        eidos_bridge::CStrPtr cand_raw = run_extract(candidate);
        if (cand_raw) {
          jsoncons::json cand_parsed = jsoncons::json::parse(cand_raw.get());
          if (is_diag_healthy(cand_parsed)) {
            if (ctx.metrics != nullptr) {
              ctx.metrics->eidos_refits += 1;
            }
            const std::string saved_rules = serialize_and_persist_model(
                candidate, spec.save_model_key, spec.model_path,
                spec.model_meta_path, spec.mode, 1, impl_->opts, dict, ctx);
            auto next = std::make_shared<EidosModelCache::Entry>();
            next->model = std::move(candidate);
            next->rules_json =
                saved_rules.empty() ? entry->rules_json : saved_rules;
            next->frozen = true;
            next->refit_count = entry->refit_count + 1;
            cache->put(impl_->cache_key, std::move(next));
            eidos_bridge::emit_extract_output(cand_raw.get(), spec.key,
                                              spec.include_regions, spec.diag,
                                              impl_->opts, values, dict, ctx);
            return;
          }
        }
      }
      // Refit failed: preserve existing cached model (no cache poisoning!)
      if (ctx.metrics != nullptr) {
        ctx.metrics->eidos_refit_failures += 1;
      }
      auto updated = std::make_shared<EidosModelCache::Entry>(*entry);
      updated->refit_count = entry->refit_count + 1;
      cache->put(impl_->cache_key, std::move(updated));
    }

    // Emit original diagnostic/result (throws if strict_eidos)
    eidos_bridge::emit_extract_output(raw.get(), spec.key, spec.include_regions,
                                      spec.diag, impl_->opts, values, dict,
                                      ctx);
    return;
  }

  // Cold cache or warmup phase
  std::lock_guard<std::mutex> lock(impl_->fit_mu);
  entry = cache->get(impl_->cache_key);
  if (entry && entry->model && entry->frozen) {
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_cache_hits += 1;
    }
    eidos_bridge::CStrPtr raw = run_extract(entry->model);
    eidos_bridge::emit_extract_output(raw.get(), spec.key, spec.include_regions,
                                      spec.diag, impl_->opts, values, dict,
                                      ctx);
    return;
  }

  if (ctx.metrics != nullptr) {
    ctx.metrics->eidos_cache_misses += 1;
  }

  // Try loading persisted model from disk on cold start
  if (!entry && !spec.model_path.empty() &&
      std::filesystem::exists(spec.model_path)) {
    const std::string rules_str =
        eidos_bridge::read_file_or_throw(spec.model_path, "eidos_auto model");
    eidos_bridge::ModelPtr loaded(
        eidos_load_rules_json(rules_str.data(), rules_str.size()),
        eidos_bridge::ModelDeleter{});
    if (loaded) {
      loaded = apply_bind_if_present(std::move(loaded), spec.bind);
      if (ctx.metrics != nullptr) {
        ctx.metrics->eidos_model_loads += 1;
      }
      auto disk_entry = std::make_shared<EidosModelCache::Entry>();
      disk_entry->model = loaded;
      disk_entry->rules_json = rules_str;
      disk_entry->frozen = true;
      cache->put(impl_->cache_key, std::move(disk_entry));
      if (!spec.save_model_key.empty()) {
        scraper::insert_into_json(dict, spec.save_model_key,
                                  jsoncons::json::parse(rules_str),
                                  impl_->opts);
      }
      eidos_bridge::CStrPtr raw = run_extract(loaded);
      eidos_bridge::emit_extract_output(raw.get(), spec.key,
                                        spec.include_regions, spec.diag,
                                        impl_->opts, values, dict, ctx);
      return;
    }
  }

  const uint32_t target_warmup = spec.warmup_docs == 0 ? 1 : spec.warmup_docs;
  auto next = entry ? std::make_shared<EidosModelCache::Entry>(*entry)
                    : std::make_shared<EidosModelCache::Entry>();

  eidos_bridge::ModelPtr fitted;
  size_t fit_doc_count = 1;
  if (target_warmup > 1) {
    next->warmup_htmls.push_back(ensure_html());
    fit_doc_count = next->warmup_htmls.size();
    fitted = run_fit_batch(next->warmup_htmls);
  } else {
    fitted = run_fit_single();
  }

  if (!fitted) {
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_fit_failures += 1;
    }
    throw std::runtime_error("eidos_auto: failed to induce model from document");
  }

  const bool should_freeze = fit_doc_count >= target_warmup;
  std::string rules_str;
  if (should_freeze) {
    rules_str = serialize_and_persist_model(
        fitted, spec.save_model_key, spec.model_path, spec.model_meta_path,
        spec.mode, fit_doc_count, impl_->opts, dict, ctx);
    next->warmup_htmls.clear();
  } else if (!spec.save_model_key.empty()) {
    eidos_bridge::CStrPtr rc(eidos_save_rules_json(fitted.get()));
    if (rc) {
      rules_str = rc.get();
      scraper::insert_into_json(dict, spec.save_model_key,
                                jsoncons::json::parse(rules_str), impl_->opts);
    }
  }

  next->model = fitted;
  next->rules_json = std::move(rules_str);
  next->frozen = should_freeze;
  cache->put(impl_->cache_key, std::move(next));

  eidos_bridge::CStrPtr raw = run_extract(fitted);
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
      : spec(std::move(s)), opts(o), format(parse_distill_format(spec.format)) {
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
  cfg.enable_cetd_boilerplate_removal = spec.cetd;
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

// ── EidosInspectStep ─────────────────────────────────────────────────────────

struct EidosInspectStep::Impl {
  EidosInspectSpec spec;
  InsertOptions opts;
  eidos_bridge::ModelPtr model;
  bool loaded_from_path = false;
  eidos_bridge::CompiledCss css;

  Impl(EidosInspectSpec s, InsertOptions o) : spec(std::move(s)), opts(o) {
    if (!spec.model.empty() || !spec.model_path.empty()) {
      model = load_model_from_spec(spec.model, spec.model_path,
                                   "eidos_inspect model",
                                   jsoncons::json::null(), &loaded_from_path);
    } else if (spec.model_id.empty()) {
      throw std::runtime_error(
          "eidos_inspect requires model, model_path, or model_id");
    }
    css = eidos_bridge::compile_css_spec(spec.css);
  }
};

EidosInspectStep::EidosInspectStep(EidosInspectSpec spec, InsertOptions opts)
    : impl_(std::make_shared<const Impl>(std::move(spec), opts)) {}

void EidosInspectStep::apply(Node node, std::vector<std::string> &values,
                             jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  const auto &spec = impl_->spec;
  eidos_bridge::ModelPtr active_model = impl_->model;
  if (!active_model && !spec.model_id.empty()) {
    if (ctx.eidos_model_cache == nullptr) {
      throw std::runtime_error(
          "eidos_inspect: no model cache available for model_id '" +
          spec.model_id + "'");
    }
    auto *cache = static_cast<EidosModelCache *>(ctx.eidos_model_cache);
    auto entry = cache->get(spec.model_id);
    if (!entry || !entry->model) {
      throw std::runtime_error(
          "eidos_inspect: model_id '" + spec.model_id + "' not found in cache");
    }
    active_model = entry->model;
    if (ctx.metrics != nullptr) {
      ctx.metrics->eidos_cache_hits += 1;
    }
  } else if (impl_->loaded_from_path && ctx.metrics != nullptr) {
    ctx.metrics->eidos_model_loads += 1;
  }

  const eidos_extract_options_t ext_opts = eidos_bridge::to_eidos_extract_opts(
      spec.normalize, spec.base_url, impl_->css, nullptr, spec.bipartite_slots);

  eidos_bridge::CStrPtr raw;
  if (eidos_bridge::is_root_node(node, ctx.source_doc)) {
    eidos::LxqDocumentRef doc_ref(*ctx.source_doc);
    raw.reset(eidos_inspect_tree(active_model.get(), doc_ref, &ext_opts));
  } else {
    const std::string html = node.OuterHtml().value_or(std::string{});
    raw.reset(eidos_inspect_html(active_model.get(), html.data(), html.size(),
                                 &ext_opts));
  }
  if (!raw) {
    throw std::runtime_error("eidos_inspect() returned null");
  }
  if (!spec.key.empty()) {
    scraper::insert_into_json(dict, spec.key, jsoncons::json(raw.get()),
                              impl_->opts);
    values.clear();
  } else {
    values.emplace_back(raw.get());
  }
}

// ── Standalone eidos_api helpers ─────────────────────────────────────────────

namespace eidos_api {

std::string fit_documents(const std::vector<std::string> &html_docs,
                          const EidosFitSpec &spec) {
  if (html_docs.empty()) {
    throw std::runtime_error("eidos_fit_documents: html_docs cannot be empty");
  }
  const eidos_fit_mode_t fit_mode = parse_fit_mode(spec.mode);
  eidos_bridge::ContextPtr runtime_ctx;
  if (has_context_spec(spec.context)) {
    runtime_ctx = eidos_bridge::build_context(spec.context);
  }
  const eidos_bridge::CompiledCss css = eidos_bridge::compile_css_spec(spec.css);
  SeedPointers seeds;
  seeds.build(spec.wanted_seeds, spec.labeled_seeds);

  const eidos_config_t cfg =
      build_fit_config(spec, fit_mode, seeds, runtime_ctx, css);

  std::vector<const char *> ptrs;
  std::vector<size_t> lens;
  ptrs.reserve(html_docs.size());
  lens.reserve(html_docs.size());
  for (const auto &doc : html_docs) {
    ptrs.push_back(doc.data());
    lens.push_back(doc.size());
  }

  eidos_bridge::ModelPtr model(
      eidos_fit_html(ptrs.data(), lens.data(), ptrs.size(), &cfg),
      eidos_bridge::ModelDeleter{});
  if (!model) {
    throw std::runtime_error(
        "eidos_fit_documents: failed to induce model from documents");
  }
  model = apply_bind_if_present(std::move(model), spec.bind);

  eidos_bridge::CStrPtr rules_cstr(eidos_save_rules_json(model.get()));
  if (!rules_cstr) {
    throw std::runtime_error(
        "eidos_fit_documents: eidos_save_rules_json() returned null");
  }
  std::string rules_str(rules_cstr.get());
  if (!spec.model_path.empty()) {
    eidos_bridge::atomic_write_file(spec.model_path, rules_str);
    eidos_bridge::write_model_meta_sidecar(spec.model_meta_path, spec.mode,
                                           html_docs.size(), spec.model_path);
  }
  return rules_str;
}

std::string export_xsel2_spec(const std::string &model_json_or_path) {
  auto model = load_model_from_spec(model_json_or_path, "",
                                    "eidos export_xsel2_spec",
                                    jsoncons::json::null());
  eidos_bridge::CStrPtr out(eidos_export_xsel2_spec(model.get()));
  if (!out) {
    throw std::runtime_error("eidos_export_xsel2_spec() returned null");
  }
  return std::string(out.get());
}

std::string export_schema(const std::string &model_json_or_path,
                          const std::string &format) {
  const eidos_schema_format_t fmt = parse_schema_format(format);
  auto model = load_model_from_spec(model_json_or_path, "",
                                    "eidos export_schema",
                                    jsoncons::json::null());
  eidos_bridge::CStrPtr out(eidos_export_schema(model.get(), fmt));
  if (!out) {
    throw std::runtime_error("eidos_export_schema() returned null");
  }
  return std::string(out.get());
}

std::string emit_template(const std::string &model_json_or_path,
                          const std::string &dialect) {
  const eidos_template_dialect_t d = parse_template_dialect(dialect);
  auto model = load_model_from_spec(model_json_or_path, "",
                                    "eidos emit_template",
                                    jsoncons::json::null());
  eidos_bridge::CStrPtr out(eidos_emit_template(model.get(), d));
  if (!out) {
    throw std::runtime_error("eidos_emit_template() returned null");
  }
  return std::string(out.get());
}

std::string inspect_html(const std::string &model_json_or_path,
                         const std::string &html, bool normalize,
                         const std::string &base_url, bool bipartite_slots,
                         const EidosCssSpec &css_spec) {
  auto model = load_model_from_spec(model_json_or_path, "",
                                    "eidos inspect_html",
                                    jsoncons::json::null());
  const eidos_bridge::CompiledCss css = eidos_bridge::compile_css_spec(css_spec);
  const eidos_extract_options_t ext_opts = eidos_bridge::to_eidos_extract_opts(
      normalize, base_url, css, nullptr, bipartite_slots);
  eidos_bridge::CStrPtr out(
      eidos_inspect_html(model.get(), html.data(), html.size(), &ext_opts));
  if (!out) {
    throw std::runtime_error("eidos_inspect_html() returned null");
  }
  return std::string(out.get());
}

} // namespace eidos_api

} // namespace scraper
