#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <iostream>
#include <lxml2-query.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace scraper {

#ifdef XSEL_ENABLE_DEBUG_TRACE
#include <cstdint>
struct StepDebugObserver {
  virtual ~StepDebugObserver() = default;
  virtual void *on_extractor_enter(std::string_view name,
                                   size_t match_count) = 0;
  virtual void on_extractor_exit(void *token, uint64_t duration_ns) = 0;
  virtual void *on_node_enter(size_t index, Node node) = 0;
  virtual void on_node_exit(void *token, uint64_t duration_ns, bool skipped,
                            bool aborted) = 0;
  virtual void *on_finalize_enter() = 0;
  virtual void on_finalize_exit(void *token, uint64_t duration_ns) = 0;
};
#endif

struct ExtractionOptions {
  ErrorPolicy error_policy = ErrorPolicy::LogAndContinue;
  std::vector<std::string> *errors = nullptr;
  bool *aborted = nullptr;
  ExtractionMetrics *metrics = nullptr;
  bool strict_js = false;
  size_t max_scan_bytes = 0;
  size_t max_digger_tokens = 0;
  js::JsConfig js_config;
  const std::vector<js::JsMockSpec> *js_mocks = nullptr;
  const std::vector<std::string> *js_spies = nullptr;
  std::shared_ptr<js::JsSession> *js_session = nullptr;
  bool strict_eidos = false;
  const Document *source_doc = nullptr;
  const std::vector<std::string> *eidos_context_files = nullptr;
  void *eidos_model_cache = nullptr;
#ifdef XSEL_ENABLE_DEBUG_TRACE
  void *step_debug = nullptr;
  StepDebugObserver *step_observer = nullptr;
#endif

  [[nodiscard]] ExecutionContext make_context(std::ostream *err_stream = nullptr) const noexcept {
    ExecutionContext ctx;
    ctx.metrics = metrics;
    ctx.error_policy = error_policy;
    ctx.errors = errors;
    ctx.error_stream = err_stream;
    ctx.strict_js = strict_js;
    ctx.max_scan_bytes = max_scan_bytes;
    ctx.max_digger_tokens = max_digger_tokens;
    ctx.js_config = js_config;
    ctx.js_mocks = js_mocks;
    ctx.js_spies = js_spies;
    ctx.js_session = js_session;
    ctx.strict_eidos = strict_eidos;
    ctx.source_doc = source_doc;
    ctx.eidos_context_files = eidos_context_files;
    ctx.eidos_model_cache = eidos_model_cache;
#ifdef XSEL_ENABLE_DEBUG_TRACE
    ctx.step_debug = step_debug;
#endif
    return ctx;
  }

  void inherit_from(const ExecutionContext &ctx) noexcept {
    metrics = ctx.metrics;
    error_policy = ctx.error_policy;
    errors = ctx.errors;
    strict_js = ctx.strict_js;
    max_scan_bytes = ctx.max_scan_bytes;
    max_digger_tokens = ctx.max_digger_tokens;
    js_config = ctx.js_config;
    js_mocks = ctx.js_mocks;
    js_spies = ctx.js_spies;
    js_session = ctx.js_session;
    strict_eidos = ctx.strict_eidos;
    source_doc = ctx.source_doc;
    eidos_context_files = ctx.eidos_context_files;
    eidos_model_cache = ctx.eidos_model_cache;
#ifdef XSEL_ENABLE_DEBUG_TRACE
    step_debug = ctx.step_debug;
#endif
  }
};

class Extractor {
public:
  Extractor() = default;
  Extractor(SelectorPtr selector, std::string_view name)
      : selector_(std::move(selector)),
        name_(name),
        name_segments_(name_.empty() ? std::vector<std::string>{}
                                     : split_dict_path(name_, true)) {}

  void append_step(std::shared_ptr<Step> step);

  [[nodiscard]] const std::vector<std::shared_ptr<Step>> &
  steps() const noexcept {
    return steps_;
  }

  void set_steps(std::vector<std::shared_ptr<Step>> steps) {
    steps_ = std::move(steps);
  }

  [[nodiscard]] const std::string &name() const noexcept { return name_; }

  [[nodiscard]] const SelectorPtr &selector() const noexcept {
    return selector_;
  }

  void extract(QueryResult &selection, jsoncons::json &dest,
               std::string_view err_prefix, std::ostream &stream = std::cerr);

  void extract(QueryResult &selection, jsoncons::json &dest,
               std::string_view err_prefix, std::ostream &stream,
               const ExtractionOptions &opts);

private:
  std::vector<std::shared_ptr<Step>> steps_;
  SelectorPtr selector_;
  std::string name_;
  std::vector<std::string> name_segments_;
};

/// Formats and handles a step exception according to `opts.error_policy`.
void handle_step_error(const std::exception &e, std::string_view err_prefix,
                       std::string_view name, std::ostream &stream,
                       const ExtractionOptions &opts);

} // namespace scraper
