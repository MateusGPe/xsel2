#pragma once

#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include <absl/container/flat_hash_map.h>
#include <cstdint>
#include <jsoncons/json.hpp>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xsel_debug {

struct StepSourceLoc {
  std::string file;
  int line = 0;
  int column = 0;
  std::string label;

  [[nodiscard]] bool empty() const noexcept {
    return line == 0 && file.empty() && label.empty();
  }
  [[nodiscard]] jsoncons::json to_json() const;
};

struct StepDebugConfig {
  bool enabled = true;
  bool capture_values_diff = true;
  bool capture_dict_diff = true;
  bool capture_slots_diff = true;
  bool capture_node_summary = true;
  bool capture_timings = true;
  bool step_by_step = false;
  bool break_on_error = false;
  std::vector<int> break_lines;
  std::vector<std::string> break_labels;
  std::vector<std::string> break_steps;
  size_t max_nodes = 16384;
};

struct ListDiffEntry {
  size_t index = 0;
  std::string old_val;
  std::string new_val;
};

struct ListDiff {
  size_t unchanged_count = 0;
  std::vector<std::string> added;
  std::vector<std::string> removed;
  std::vector<ListDiffEntry> modified;

  [[nodiscard]] bool empty() const noexcept {
    return added.empty() && removed.empty() && modified.empty();
  }
  [[nodiscard]] jsoncons::json to_json() const;
};

struct JsonDiffEntry {
  std::string path;
  std::string op; // "set" | "change" | "remove"
  jsoncons::json old_val = jsoncons::json::null();
  jsoncons::json new_val = jsoncons::json::null();
};

struct JsonDiff {
  std::vector<JsonDiffEntry> entries;

  [[nodiscard]] bool empty() const noexcept { return entries.empty(); }
  [[nodiscard]] jsoncons::json to_json() const;
};

struct SlotsDiff {
  std::vector<std::string> added;
  std::vector<std::string> changed;
  std::vector<std::string> removed;

  [[nodiscard]] bool empty() const noexcept {
    return added.empty() && changed.empty() && removed.empty();
  }
  [[nodiscard]] jsoncons::json to_json() const;
};

struct NodeSummary {
  bool valid = false;
  std::string tag;
  std::string id;
  std::string classes;
  size_t child_count = 0;
  std::string text_preview;

  [[nodiscard]] jsoncons::json to_json() const;
};

[[nodiscard]] ListDiff compute_list_diff(const std::vector<std::string> &before,
                                         const std::vector<std::string> &after);

[[nodiscard]] JsonDiff compute_json_diff(const jsoncons::json &before,
                                         const jsoncons::json &after);

[[nodiscard]] SlotsDiff compute_slots_diff(
    const absl::flat_hash_map<std::string, std::vector<std::string>> &before,
    const absl::flat_hash_map<std::string, std::vector<std::string>> &after);

[[nodiscard]] NodeSummary summarize_node(Node node, size_t max_text_len = 80);

struct TraceNode {
  enum class Kind {
    ScraperRun,
    ExtractorPass,
    FinalizePass,
    NodeMatch,
    StepExec,
    Branch,
    Guard,
    Assertion,
    Breakpoint,
    DebugPrint
  };

  size_t seq = 0;
  Kind kind = Kind::StepExec;
  std::string name;
  StepSourceLoc loc;
  NodeSummary node;
  uint64_t duration_ns = 0;
  bool skipped = false;
  bool aborted = false;
  std::string error;
  ListDiff values_diff;
  JsonDiff dict_diff;
  SlotsDiff slots_diff;
  std::vector<TraceNode> children;

  [[nodiscard]] static std::string_view kind_name(Kind k) noexcept;
  [[nodiscard]] jsoncons::json to_json() const;
};

struct StepTraceReport {
  TraceNode root;
  size_t total_steps = 0;
  size_t total_extractors = 0;
  size_t total_errors = 0;
  size_t total_skips = 0;
  size_t total_aborts = 0;
  uint64_t total_duration_ns = 0;
  size_t dropped_nodes = 0;

  [[nodiscard]] bool empty() const noexcept {
    return root.children.empty() && total_steps == 0;
  }
  [[nodiscard]] jsoncons::json to_json() const;
  [[nodiscard]] std::string to_pretty_text(bool color = false) const;
};

class StepTraceSink {
public:
  virtual ~StepTraceSink() = default;
  virtual void on_enter(const TraceNode &) {}
  virtual void on_exit(const TraceNode &) {}
  virtual void on_error(const TraceNode &) {}
};

enum class BreakpointAction { Continue, StepNext, StepInto, Abort };

struct StepBreakpointView {
  std::string name;
  StepSourceLoc loc;
  NodeSummary node;
  const std::vector<std::string> *values = nullptr;
  const jsoncons::json *dict = nullptr;
  const absl::flat_hash_map<std::string, std::vector<std::string>> *slots =
      nullptr;
  std::vector<std::string> call_stack;
};

class StepDebugHook {
public:
  virtual ~StepDebugHook() = default;
  virtual BreakpointAction on_break(const StepBreakpointView &view) = 0;
};

struct StateSnapshot {
  std::vector<std::string> values;
  jsoncons::json dict = jsoncons::json::null();
  absl::flat_hash_map<std::string, std::vector<std::string>> slots;
};

#ifdef XSEL_ENABLE_DEBUG_TRACE
class StepDebugSession : public scraper::StepDebugObserver {
#else
class StepDebugSession {
#endif
public:
  StepDebugSession() = default;

  void set_config(const StepDebugConfig &cfg) { config_ = cfg; }
  [[nodiscard]] const StepDebugConfig &config() const noexcept {
    return config_;
  }

  void set_sink(std::shared_ptr<StepTraceSink> sink) {
    sink_ = std::move(sink);
  }
  void set_hook(std::shared_ptr<StepDebugHook> hook) {
    hook_ = std::move(hook);
  }
  [[nodiscard]] const std::shared_ptr<StepDebugHook> &hook() const noexcept {
    return hook_;
  }

  void set_trace_active(bool active) noexcept { trace_active_ = active; }
  [[nodiscard]] bool trace_active() const noexcept { return trace_active_; }

  void save_snapshot(std::string_view label, StateSnapshot snap);
  [[nodiscard]] const StateSnapshot *
  get_snapshot(std::string_view label) const noexcept;

  void reset();
  [[nodiscard]] const StepTraceReport &report() const noexcept {
    return report_;
  }
  [[nodiscard]] StepTraceReport &mutable_report() noexcept { return report_; }

  void run(scraper::Scraper &sc, Document &doc, jsoncons::json &out,
           std::string_view error_prefix = "debug");

  // Internal trace tree management used by DebugWrapperStep & debug steps
  TraceNode *push_node(TraceNode::Kind kind, std::string name,
                       const StepSourceLoc &loc = {},
                       const NodeSummary &node_sum = {});
  void pop_node(TraceNode *expected, uint64_t duration_ns);
  void record_event(TraceNode event);

#ifdef XSEL_ENABLE_DEBUG_TRACE
  void *on_extractor_enter(std::string_view name, size_t match_count) override;
  void on_extractor_exit(void *token, uint64_t duration_ns) override;
  void *on_node_enter(size_t index, Node node) override;
  void on_node_exit(void *token, uint64_t duration_ns, bool skipped,
                    bool aborted) override;
  void *on_finalize_enter() override;
  void on_finalize_exit(void *token, uint64_t duration_ns) override;
#endif

  [[nodiscard]] bool should_break(std::string_view step_name,
                                  const StepSourceLoc &loc,
                                  bool is_explicit_bp = false) const;
  BreakpointAction trigger_break(std::string_view name,
                                 const StepSourceLoc &loc, Node node,
                                 const std::vector<std::string> &values,
                                 const jsoncons::json &dict,
                                 const scraper::ExecutionContext &ctx);

  [[nodiscard]] static StepDebugSession *
  from_ctx(const scraper::ExecutionContext &ctx) noexcept {
#ifdef XSEL_ENABLE_DEBUG_TRACE
    return static_cast<StepDebugSession *>(ctx.step_debug);
#else
    (void)ctx;
    return nullptr;
#endif
  }

private:
  StepDebugConfig config_;
  std::shared_ptr<StepTraceSink> sink_;
  std::shared_ptr<StepDebugHook> hook_;
  bool trace_active_ = true;
  bool step_mode_ = false;
  int step_over_depth_ = -1;
  size_t next_seq_ = 1;
  size_t node_count_ = 0;
  StepTraceReport report_;
  std::vector<TraceNode *> stack_;
  absl::flat_hash_map<std::string, StateSnapshot> snapshots_;
};

using SourceLocMap = absl::flat_hash_map<const void *, StepSourceLoc>;

struct DslDebugParseResult {
  absl::flat_hash_map<std::string, scraper::ScraperBuilder> scrapers;
  SourceLocMap loc_map;
};

class DslDebugParser {
public:
  [[nodiscard]] DslDebugParseResult parse(const std::string &dsl_source,
                                          std::string_view filename = "<dsl>");
  [[nodiscard]] DslDebugParseResult parse_file(const std::string &filepath);
};

class ScraperInstrumenter {
public:
  static void instrument(scraper::Scraper &sc, StepDebugSession &session,
                         const SourceLocMap *loc_map = nullptr);
  static void instrument_steps(std::vector<std::shared_ptr<scraper::Step>> &steps,
                               StepDebugSession &session,
                               const SourceLocMap *loc_map = nullptr);
};

} // namespace xsel_debug
