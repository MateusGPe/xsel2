#pragma once

#include "scraper/js/js_session.hpp"
#include "scraper/metrics.hpp"
#include <absl/container/flat_hash_map.h>
#include <cstddef>
#include <jsoncons/json.hpp>
#include <lxml2-query.h>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

namespace scraper {

enum class ErrorPolicy {
  LogAndContinue, ///< Format error to error_stream, clear values, continue
  ThrowOnError,   ///< Rethrow step exceptions immediately
  CollectErrors   ///< Append formatted error to errors vector, clear values, continue
};

/**
 * Per-node execution context shared across steps inside an Extractor pass
 * (named value slots for save/restore, short-circuit control flags, metrics,
 * and parser guardrails).
 */
struct ExecutionContext {
  absl::flat_hash_map<std::string, std::vector<std::string>> slots;
  bool skip_item = false;
  bool abort_scraper = false;
  ExtractionMetrics *metrics = nullptr;
  ErrorPolicy error_policy = ErrorPolicy::LogAndContinue;
  std::vector<std::string> *errors = nullptr;
  std::ostream *error_stream = nullptr;
  bool strict_js = false;
  bool strict_eidos = false;
  const Document *source_doc = nullptr;
  const std::vector<std::string> *eidos_context_files = nullptr;
  void *eidos_model_cache = nullptr;
  size_t max_scan_bytes = 0;
  size_t max_digger_tokens = 0;
  js::JsConfig js_config;
  const std::vector<js::JsMockSpec> *js_mocks = nullptr;
  const std::vector<std::string> *js_spies = nullptr;
  std::shared_ptr<js::JsSession> *js_session = nullptr;
  std::shared_ptr<js::JsSession> owned_js_session;
#ifdef XSEL_ENABLE_DEBUG_TRACE
  void *step_debug = nullptr;
#endif

  [[nodiscard]] js::JsSession &ensure_js_session(lxq::NativeDocPtr doc) {
    std::shared_ptr<js::JsSession> &slot =
        js_session != nullptr ? *js_session : owned_js_session;
    if (!slot) {
      slot = js::make_js_session(doc, js_config);
      if (js_mocks != nullptr) {
        for (const auto &m : *js_mocks) {
          slot->apply_mock(m);
        }
      }
      if (js_spies != nullptr) {
        for (const auto &s : *js_spies) {
          slot->spy(s);
        }
      }
    }
    return *slot;
  }

  void inc(size_t ExtractionMetrics::*field, size_t delta = 1) noexcept {
    if (metrics != nullptr && field != nullptr) {
      metrics->*field += delta;
    }
  }
};

/**
 * Base interface for all extraction, transformation, and JSON pipeline steps
 * executed by an Extractor.
 */
class Step {
public:
  virtual ~Step() = default;

  virtual void apply(Node node, std::vector<std::string> &values,
                     jsoncons::json &dict) = 0;

  virtual void apply(Node node, std::vector<std::string> &values,
                     jsoncons::json &dict, ExecutionContext &) {
    apply(node, values, dict);
  }
};

/**
 * Convenience base class for steps whose primary logic lives in the
 * 4-argument `ExecutionContext` overload.
 */
class ContextAwareStep : public Step {
public:
  using Step::apply;

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) final {
    ExecutionContext empty_ctx;
    apply(node, values, dict, empty_ctx);
  }
};

/**
 * Convenience base class for JSON-transforming steps that operate directly
 * on the target dictionary/document.
 */
class JsonTransformStep : public Step {
public:
  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) final {
    ExecutionContext empty_ctx;
    apply(node, values, dict, empty_ctx);
  }

  void apply(Node, std::vector<std::string> &, jsoncons::json &dict,
             ExecutionContext &ctx) final {
    dict = transform(dict, ctx);
  }

protected:
  [[nodiscard]] virtual jsoncons::json
  transform(const jsoncons::json &input) const {
    return input;
  }

  [[nodiscard]] virtual jsoncons::json
  transform(const jsoncons::json &input, ExecutionContext &) const {
    return transform(input);
  }
};

} // namespace scraper
