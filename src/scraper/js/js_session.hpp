#pragma once

#include "scraper/js/js_debug.hpp"
#include <cstddef>
#include <jsoncons/json.hpp>
#include <lxml2-query.h>
#include <map>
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

/// Customization options for the embedded browser shim environment.
struct JsShimConfig {
  bool enable_storage = true;
  bool enable_fetch_stub = true;
  bool enable_observers = true;
  bool enable_timers = true;
  bool enable_dom_polyfills = true;
  bool enable_crypto = true;
  bool enable_encoding = true;

  std::string user_agent = "Mozilla/5.0 (X11; Linux x86_64) xsel2/0.7";
  std::string platform = "Linux x86_64";
  std::string language = "en-US";
  std::vector<std::string> languages = {"en-US", "en"};

  int screen_width = 1920;
  int screen_height = 1080;
  int inner_width = 1920;
  int inner_height = 1080;
  double device_pixel_ratio = 1.0;

  std::string referrer;
  std::vector<std::string> initial_cookies;
  std::map<std::string, std::string> initial_local_storage;
  std::map<std::string, std::string> initial_session_storage;
  int max_interval_ticks = 3;
  std::string custom_init_js;
};

[[nodiscard]] jsoncons::json shim_config_to_json(const JsShimConfig &cfg);
[[nodiscard]] JsShimConfig json_to_shim_config(const jsoncons::json &j);

/// Configuration for creating a per-document JsSession.
struct JsConfig {
  JsLimits limits{};
  bool enable_browser_shims = true;
  std::string url = "about:blank";
  JsShimConfig shims{};
  JsDebugConfig debug{};
  std::shared_ptr<JsTraceSink> trace_sink;
};

/// Contextual values bound into a single JS evaluation call.
struct JsEvalBindings {
  lxq::NativeNodePtr node = nullptr;
  const std::vector<std::string> *values = nullptr;
  const jsoncons::json *dict = nullptr;
  lxq::NativeNodePtr current_script = nullptr;
};

/// Result of evaluating a JS snippet. `has_value` is false when JS returns `undefined`.
struct JsEvalResult {
  bool has_value = false;
  jsoncons::json value = jsoncons::json::null();
};

/// Recorded outbound `fetch()` call captured by the browser shim.
struct JsFetchRequestRecord {
  std::string url;
  std::string method = "GET";
  jsoncons::json headers = jsoncons::json::object();
  std::string body;
  bool matched = false;
};

/// Recorded `navigator.sendBeacon()` call captured by the browser shim.
struct JsBeaconRecord {
  std::string url;
  std::string data;
};

/// Snapshot of data written to browser shims and globals during a JsSession.
struct JsShimState {
  std::map<std::string, std::string> local_storage;
  std::map<std::string, std::string> session_storage;
  std::map<std::string, std::string> cookies;
  std::string location_href;
  int history_length = 1;
  jsoncons::json history_state = jsoncons::json::null();
  std::vector<JsFetchRequestRecord> fetch_requests;
  std::vector<JsBeaconRecord> beacons;
  jsoncons::json performance_entries = jsoncons::json::array();
  jsoncons::json window_globals = jsoncons::json::object();
  std::map<std::string, jsoncons::json> extra;

  [[nodiscard]] bool empty() const noexcept;
  [[nodiscard]] jsoncons::json to_json() const;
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

  /// Returns a snapshot of data set on browser shims and new window globals.
  [[nodiscard]] virtual JsShimState shim_state() const = 0;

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
