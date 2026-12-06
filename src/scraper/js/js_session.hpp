#pragma once

#include "scraper/js/js_debug.hpp"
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
  JsDebugConfig debug{};
  std::shared_ptr<JsTraceSink> trace_sink;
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

  /// Applies a data-driven mock specification to this session.
  virtual void apply_mock(const JsMockSpec &spec) = 0;

  /// Wraps an existing function at `path` to record calls in debug_report().
  virtual void spy(std::string_view path) = 0;

  /// Returns the current structured debug/trace report for this session.
  [[nodiscard]] virtual JsDebugReport debug_report() const = 0;

  /// Clears accumulated trace records in this session.
  virtual void clear_debug_report() = 0;

  // ── Convenience mock helpers (delegate to apply_mock) ────────────────────
  void mock_value(std::string_view path, const jsoncons::json &value) {
    apply_mock(MockValueSpec{std::string(path), value});
  }
  void mock_fn(std::string_view path, std::string_view js_code) {
    apply_mock(MockFnSpec{std::string(path), std::string(js_code)});
  }
  void mock_fn_return(std::string_view path, const jsoncons::json &value) {
    apply_mock(MockFnReturnSpec{std::string(path), value});
  }
  void mock_fetch(std::string_view url_pattern, int status,
                  std::string_view body,
                  const jsoncons::json &headers = jsoncons::json::object()) {
    apply_mock(MockFetchSpec{std::string(url_pattern), status,
                             std::string(body), headers});
  }
  void mock_storage(std::string_view kind, std::string_view key,
                    std::string_view value) {
    apply_mock(
        MockStorageSpec{std::string(kind), std::string(key), std::string(value)});
  }
  void mock_match_media(std::string_view query, bool matches) {
    apply_mock(MockMatchMediaSpec{std::string(query), matches});
  }
  void mock_now(double epoch_ms) { apply_mock(MockNowSpec{epoch_ms}); }
};

/// Creates a new sandboxed JS session bound to `doc` (QuickJS when enabled).
[[nodiscard]] std::shared_ptr<JsSession>
make_js_session(lxq::NativeDocPtr doc, const JsConfig &config = {});

} // namespace scraper::js
