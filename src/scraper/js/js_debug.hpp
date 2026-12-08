#pragma once

#include <cstddef>
#include <jsoncons/json.hpp>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace scraper::js {

/// Controls how missing property reads or method calls behave when traced.
enum class MissingAccessMode { LogOnly, AutoStub, StrictThrow };

/// Opt-in debugging and instrumentation settings for a JsSession.
struct JsDebugConfig {
  bool enabled = false;
  bool trace_calls = false;
  bool trace_dom_mutations = false;
  bool trace_missing_access = false;
  MissingAccessMode missing_access_mode = MissingAccessMode::LogOnly;
  bool capture_console = false;
  bool echo_console_stderr = false;
  size_t max_trace_entries = 4096;

  /// Convenience preset enabling all tracing channels.
  [[nodiscard]] static JsDebugConfig
  all(MissingAccessMode mode = MissingAccessMode::LogOnly,
      bool echo_stderr = false) noexcept {
    JsDebugConfig cfg;
    cfg.enabled = true;
    cfg.trace_calls = true;
    cfg.trace_dom_mutations = true;
    cfg.trace_missing_access = true;
    cfg.missing_access_mode = mode;
    cfg.capture_console = true;
    cfg.echo_console_stderr = echo_stderr;
    return cfg;
  }

  /// Convenience preset for detecting all needed mocks without aborting on the first miss.
  [[nodiscard]] static JsDebugConfig
  detect_mocks(bool echo_stderr = false) noexcept {
    JsDebugConfig cfg = all(MissingAccessMode::AutoStub, echo_stderr);
    cfg.trace_dom_mutations = false;
    return cfg;
  }
};

struct JsCallRecord {
  size_t seq = 0;
  std::string path;
  jsoncons::json args = jsoncons::json::array();
  jsoncons::json result = jsoncons::json::null();
  std::string error;
  bool threw = false;
};

struct JsDomMutationRecord {
  size_t seq = 0;
  std::string op;
  std::string target;
  std::string name;
  std::string old_value;
  std::string new_value;
};

struct JsMissingAccessRecord {
  size_t seq = 0;
  std::string target;
  std::string property;
  std::string kind; // "read" | "call"
  jsoncons::json args = jsoncons::json::array();
};

struct JsConsoleRecord {
  size_t seq = 0;
  std::string level;
  jsoncons::json args = jsoncons::json::array();
};

/// Deduplicated, actionable mock requirement detected during JS execution.
struct JsNeededMockRecord {
  std::string kind;   // "value" | "fn" | "fetch" | "storage" | "cookie" | "match_media" | "global_error"
  std::string target; // e.g. "window", "localStorage", "fetch", "document.cookie"
  std::string key;    // property name, URL, storage key, media query, or symbol
  std::string path;   // dotted JS path or URL pattern
  size_t count = 1;
  jsoncons::json sample_args = jsoncons::json::array();
  std::string suggested_dsl;
  std::string suggested_python;
  std::string suggested_cli;
};

/// Aggregated trace snapshot produced by a JsSession.
struct JsDebugReport {
  std::vector<JsCallRecord> calls;
  std::vector<JsDomMutationRecord> mutations;
  std::vector<JsMissingAccessRecord> missing_accesses;
  std::vector<JsConsoleRecord> console_logs;
  std::vector<JsNeededMockRecord> needed_mocks;
  std::vector<std::string> mocked_paths;
  size_t dropped_entries = 0;

  [[nodiscard]] bool empty() const noexcept;
  [[nodiscard]] jsoncons::json to_json() const;
};

/// Optional real-time trace observer for streaming or plugin extensions.
class JsTraceSink {
public:
  virtual ~JsTraceSink() = default;
  virtual void on_call(const JsCallRecord &) {}
  virtual void on_mutation(const JsDomMutationRecord &) {}
  virtual void on_missing_access(const JsMissingAccessRecord &) {}
  virtual void on_console(const JsConsoleRecord &) {}
};

/// Data-driven mock specifications applied to a JsSession.
struct MockValueSpec {
  std::string path;
  jsoncons::json value = jsoncons::json::null();
};

struct MockFnSpec {
  std::string path;
  std::string js_code;
};

struct MockFnReturnSpec {
  std::string path;
  jsoncons::json value = jsoncons::json::null();
};

struct MockFetchSpec {
  std::string url_pattern;
  int status = 200;
  std::string body;
  jsoncons::json headers = jsoncons::json::object();
};

struct MockStorageSpec {
  std::string kind = "localStorage"; // "localStorage" | "sessionStorage"
  std::string key;
  std::string value;
};

struct MockMatchMediaSpec {
  std::string query;
  bool matches = false;
};

struct MockNowSpec {
  double epoch_ms = 0.0;
};

using JsMockSpec = std::variant<MockValueSpec, MockFnSpec, MockFnReturnSpec,
                                MockFetchSpec, MockStorageSpec,
                                MockMatchMediaSpec, MockNowSpec>;

/// Engine-agnostic bounded store for session debug traces and mocked paths.
class JsDebugStore {
public:
  explicit JsDebugStore(JsDebugConfig config = {},
                        std::shared_ptr<JsTraceSink> sink = nullptr)
      : config_(config), sink_(std::move(sink)) {}

  [[nodiscard]] const JsDebugConfig &config() const noexcept { return config_; }
  void set_config(const JsDebugConfig &config) noexcept { config_ = config; }
  void set_sink(std::shared_ptr<JsTraceSink> sink) noexcept {
    sink_ = std::move(sink);
  }

  void record_call(JsCallRecord rec);
  void record_mutation(JsDomMutationRecord rec);
  void record_missing_access(JsMissingAccessRecord rec);
  void record_console(JsConsoleRecord rec);
  void record_needed_mock(JsNeededMockRecord rec);
  void add_mocked_path(std::string path);

  [[nodiscard]] JsDebugReport report() const { return report_; }
  void clear();

private:
  template <typename T, typename NotifyFn>
  void append_bounded(std::vector<T> &vec, T rec, NotifyFn &&notify) {
    rec.seq = ++seq_;
    if (config_.max_trace_entries > 0 &&
        vec.size() >= config_.max_trace_entries) {
      ++report_.dropped_entries;
      return;
    }
    vec.push_back(std::move(rec));
    if (sink_) {
      notify(*sink_, vec.back());
    }
  }

  JsDebugConfig config_;
  std::shared_ptr<JsTraceSink> sink_;
  JsDebugReport report_;
  size_t seq_ = 0;
};

} // namespace scraper::js
