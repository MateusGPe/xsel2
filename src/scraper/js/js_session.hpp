#pragma once

#include <cstddef>
#include <jsoncons/json.hpp>
#include <lxml2-query.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace scraper::js {

/// Resource limits enforced on an embedded JS runtime session.
struct JsLimits {
  size_t memory_limit_bytes = 64ULL * 1024ULL * 1024ULL; // 64 MiB
  size_t max_stack_bytes = 1024ULL * 1024ULL;           // 1 MiB
  size_t timeout_ms = 2000;                             // 2s per eval
};

/// Configuration for creating a per-document JsSession.
struct JsConfig {
  JsLimits limits{};
  bool enable_browser_shims = true;
  std::string url = "about:blank";
};

/// Contextual values bound into a single JS evaluation call.
struct JsEvalBindings {
  lxq::NativeNodePtr node = nullptr;
  const std::vector<std::string> *values = nullptr;
  const jsoncons::json *dict = nullptr;
};

/// Result of evaluating a JS snippet. `has_value` is false when JS returns `undefined`.
struct JsEvalResult {
  bool has_value = false;
  jsoncons::json value = jsoncons::json::null();
};

/**
 * Engine-agnostic interface for a per-document sandboxed JavaScript session
 * bound to an `lxml2-query` DOM tree.
 */
class JsSession {
public:
  virtual ~JsSession() = default;

  [[nodiscard]] virtual JsEvalResult
  eval(std::string_view code, const JsEvalBindings &bindings = {},
       std::string_view filename = "<eval>") = 0;

  /// Flushes queued DOMContentLoaded/load/timer/microtask callbacks (bounded by timeout).
  virtual void flush_events() = 0;

  /// Number of DOM mutations performed through this session.
  [[nodiscard]] virtual size_t dom_mutation_count() const noexcept = 0;
};

/// Creates a new sandboxed JS session bound to `doc` (QuickJS when enabled).
[[nodiscard]] std::shared_ptr<JsSession>
make_js_session(lxq::NativeDocPtr doc, const JsConfig &config = {});

} // namespace scraper::js
