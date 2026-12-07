#include "xsel_debug/step_trace.hpp"
#include "scraper/steps/dict_steps.hpp"
#include "scraper/steps/dom_steps.hpp"
#include <algorithm>
#include <chrono>
#include <sstream>

namespace xsel_debug {

namespace {

using Clock = std::chrono::steady_clock;

std::string truncate_str(std::string_view s, size_t max_len) {
  if (s.size() <= max_len) {
    return std::string(s);
  }
  std::string out(s.substr(0, max_len));
  out.append("...");
  return out;
}

void collect_json_diff(const jsoncons::json &before,
                       const jsoncons::json &after, const std::string &prefix,
                       std::vector<JsonDiffEntry> &out) {
  if (before == after) {
    return;
  }
  if (before.is_object() && after.is_object()) {
    for (const auto &kv : before.object_range()) {
      const std::string p =
          prefix.empty() ? std::string(kv.key())
                         : prefix + "." + std::string(kv.key());
      if (!after.contains(kv.key())) {
        out.push_back({p, "remove", kv.value(), jsoncons::json::null()});
      } else {
        collect_json_diff(kv.value(), after[kv.key()], p, out);
      }
    }
    for (const auto &kv : after.object_range()) {
      if (!before.contains(kv.key())) {
        const std::string p =
            prefix.empty() ? std::string(kv.key())
                           : prefix + "." + std::string(kv.key());
        out.push_back({p, "set", jsoncons::json::null(), kv.value()});
      }
    }
    return;
  }
  const std::string p = prefix.empty() ? "<root>" : prefix;
  out.push_back(
      {p, before.is_null() ? "set" : "change", before, after});
}

class DebugWrapperStep final : public scraper::Step {
public:
  DebugWrapperStep(std::shared_ptr<scraper::Step> inner,
                   StepDebugSession *session, std::string name,
                   StepSourceLoc loc, TraceNode::Kind kind)
      : inner_(std::move(inner)), session_(session), name_(std::move(name)),
        loc_(std::move(loc)), kind_(kind) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override {
    scraper::ExecutionContext empty_ctx;
    apply(node, values, dict, empty_ctx);
  }

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override {
    if (!inner_) {
      return;
    }
    StepDebugSession *active =
        StepDebugSession::from_ctx(ctx) != nullptr
            ? StepDebugSession::from_ctx(ctx)
            : session_;
    if (active == nullptr || !active->config().enabled) {
      inner_->apply(node, values, dict, ctx);
      return;
    }

    if (active->should_break(name_, loc_, false)) {
      if (active->trigger_break(name_, loc_, node, values, dict, ctx) ==
          BreakpointAction::Abort) {
        ctx.abort_scraper = true;
        ++active->mutable_report().total_aborts;
        return;
      }
    }

    const auto &cfg = active->config();
    const bool record = active->trace_active();
    std::vector<std::string> before_vals;
    jsoncons::json before_dict;
    absl::flat_hash_map<std::string, std::vector<std::string>> before_slots;

    TraceNode *tn = nullptr;
    if (record) {
      if (cfg.capture_values_diff) {
        before_vals = values;
      }
      if (cfg.capture_dict_diff) {
        before_dict = dict;
      }
      if (cfg.capture_slots_diff) {
        before_slots = ctx.slots;
      }
      NodeSummary nsum =
          cfg.capture_node_summary ? summarize_node(node) : NodeSummary{};
      tn = active->push_node(kind_, name_, loc_, nsum);
    }

    const bool prev_skip = ctx.skip_item;
    const bool prev_abort = ctx.abort_scraper;
    const auto t0 = cfg.capture_timings ? Clock::now() : Clock::time_point{};

    std::string err_msg;
    try {
      inner_->apply(node, values, dict, ctx);
    } catch (const std::exception &e) {
      err_msg = e.what();
      if (tn != nullptr) {
        tn->error = err_msg;
      }
      ++active->mutable_report().total_errors;
      const auto dur =
          cfg.capture_timings
              ? static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        Clock::now() - t0)
                        .count())
              : 0;
      if (record && tn != nullptr) {
        if (cfg.capture_values_diff) {
          tn->values_diff = compute_list_diff(before_vals, values);
        }
        if (cfg.capture_dict_diff) {
          tn->dict_diff = compute_json_diff(before_dict, dict);
        }
        if (cfg.capture_slots_diff) {
          tn->slots_diff = compute_slots_diff(before_slots, ctx.slots);
        }
        active->pop_node(tn, dur);
      }
      if (cfg.break_on_error) {
        active->trigger_break(name_, loc_, node, values, dict, ctx);
      }
      throw;
    }

    const auto dur =
        cfg.capture_timings
            ? static_cast<uint64_t>(
                  std::chrono::duration_cast<std::chrono::nanoseconds>(
                      Clock::now() - t0)
                      .count())
            : 0;

    if (!prev_skip && ctx.skip_item) {
      ++active->mutable_report().total_skips;
    }
    if (!prev_abort && ctx.abort_scraper) {
      ++active->mutable_report().total_aborts;
    }
    ++active->mutable_report().total_steps;

    if (record && tn != nullptr) {
      if (!prev_skip && ctx.skip_item) {
        tn->skipped = true;
        tn->kind = TraceNode::Kind::Guard;
      }
      if (!prev_abort && ctx.abort_scraper) {
        tn->aborted = true;
        tn->kind = TraceNode::Kind::Guard;
      }
      if (cfg.capture_values_diff) {
        tn->values_diff = compute_list_diff(before_vals, values);
      }
      if (cfg.capture_dict_diff) {
        tn->dict_diff = compute_json_diff(before_dict, dict);
      }
      if (cfg.capture_slots_diff) {
        tn->slots_diff = compute_slots_diff(before_slots, ctx.slots);
      }
      active->pop_node(tn, dur);
    }
  }

private:
  std::shared_ptr<scraper::Step> inner_;
  StepDebugSession *session_ = nullptr;
  std::string name_;
  StepSourceLoc loc_;
  TraceNode::Kind kind_;
};

class LocCollectorObserver final : public scraper::dsl::DslParseObserver {
public:
  LocCollectorObserver(std::string_view file, SourceLocMap &map)
      : file_(file), map_(map) {}

  void on_extractor_added(const std::shared_ptr<scraper::Extractor> &ext,
                          int line, int col) override {
    if (!ext) {
      return;
    }
    map_[ext.get()] = StepSourceLoc{file_, line, col, ext->name()};
  }

  void on_step_added(const std::shared_ptr<scraper::Step> &step,
                     std::string_view name, int line, int col) override {
    if (!step) {
      return;
    }
    map_[step.get()] = StepSourceLoc{file_, line, col, std::string(name)};
  }

private:
  std::string file_;
  SourceLocMap &map_;
};

std::string infer_step_name(const scraper::Step *step,
                          const SourceLocMap *loc_map, StepSourceLoc &out_loc) {
  if (loc_map != nullptr) {
    if (auto it = loc_map->find(step); it != loc_map->end()) {
      out_loc = it->second;
      if (!out_loc.label.empty()) {
        return out_loc.label;
      }
    }
  }
  if (dynamic_cast<const scraper::TeeStep *>(step) != nullptr) {
    return "tee";
  }
  if (dynamic_cast<const scraper::SubExtractStep *>(step) != nullptr) {
    return "each";
  }
  if (auto *cond = dynamic_cast<const scraper::ConditionalStep *>(step)) {
    return cond->is_exists() ? (cond->negate() ? "unless_exists" : "when_exists")
                             : "when_match";
  }
  if (dynamic_cast<const scraper::GuardStep *>(step) != nullptr) {
    return "guard";
  }
  return "step";
}

TraceNode::Kind infer_step_kind(const scraper::Step *step) {
  if (dynamic_cast<const scraper::TeeStep *>(step) != nullptr ||
      dynamic_cast<const scraper::ConditionalStep *>(step) != nullptr) {
    return TraceNode::Kind::Branch;
  }
  if (dynamic_cast<const scraper::SubExtractStep *>(step) != nullptr) {
    return TraceNode::Kind::ExtractorPass;
  }
  if (dynamic_cast<const scraper::GuardStep *>(step) != nullptr) {
    return TraceNode::Kind::Guard;
  }
  return TraceNode::Kind::StepExec;
}

void format_pretty_node(const TraceNode &n, int indent, std::ostringstream &os) {
  for (int i = 0; i < indent; ++i) {
    os << "  ";
  }
  os << "[" << TraceNode::kind_name(n.kind) << "] " << n.name;
  if (n.loc.line > 0) {
    os << " @" << n.loc.line << ":" << n.loc.column;
  }
  if (n.duration_ns > 0) {
    os << " (" << (n.duration_ns / 1000.0) << " us)";
  }
  if (n.skipped) {
    os << " [SKIPPED]";
  }
  if (n.aborted) {
    os << " [ABORTED]";
  }
  if (!n.error.empty()) {
    os << " [ERROR: " << n.error << "]";
  }
  os << '\n';
  for (const auto &c : n.children) {
    format_pretty_node(c, indent + 1, os);
  }
}

} // namespace

jsoncons::json StepSourceLoc::to_json() const {
  jsoncons::json j = jsoncons::json::object();
  if (!file.empty()) {
    j["file"] = file;
  }
  j["line"] = line;
  j["column"] = column;
  if (!label.empty()) {
    j["label"] = label;
  }
  return j;
}

jsoncons::json ListDiff::to_json() const {
  jsoncons::json j = jsoncons::json::object();
  j["unchanged_count"] = unchanged_count;
  j["added"] = added;
  j["removed"] = removed;
  jsoncons::json mods = jsoncons::json::array();
  for (const auto &m : modified) {
    jsoncons::json item = jsoncons::json::object();
    item["index"] = m.index;
    item["old"] = m.old_val;
    item["new"] = m.new_val;
    mods.push_back(std::move(item));
  }
  j["modified"] = std::move(mods);
  return j;
}

jsoncons::json JsonDiff::to_json() const {
  jsoncons::json arr = jsoncons::json::array();
  for (const auto &e : entries) {
    jsoncons::json item = jsoncons::json::object();
    item["path"] = e.path;
    item["op"] = e.op;
    item["old"] = e.old_val;
    item["new"] = e.new_val;
    arr.push_back(std::move(item));
  }
  return arr;
}

jsoncons::json SlotsDiff::to_json() const {
  jsoncons::json j = jsoncons::json::object();
  j["added"] = added;
  j["changed"] = changed;
  j["removed"] = removed;
  return j;
}

jsoncons::json NodeSummary::to_json() const {
  jsoncons::json j = jsoncons::json::object();
  j["valid"] = valid;
  if (valid) {
    j["tag"] = tag;
    if (!id.empty()) {
      j["id"] = id;
    }
    if (!classes.empty()) {
      j["classes"] = classes;
    }
    j["child_count"] = child_count;
    if (!text_preview.empty()) {
      j["text_preview"] = text_preview;
    }
  }
  return j;
}

ListDiff compute_list_diff(const std::vector<std::string> &before,
                           const std::vector<std::string> &after) {
  ListDiff diff;
  const size_t min_len = std::min(before.size(), after.size());
  for (size_t i = 0; i < min_len; ++i) {
    if (before[i] == after[i]) {
      ++diff.unchanged_count;
    } else {
      diff.modified.push_back({i, before[i], after[i]});
    }
  }
  for (size_t i = min_len; i < after.size(); ++i) {
    diff.added.push_back(after[i]);
  }
  for (size_t i = min_len; i < before.size(); ++i) {
    diff.removed.push_back(before[i]);
  }
  return diff;
}

JsonDiff compute_json_diff(const jsoncons::json &before,
                           const jsoncons::json &after) {
  JsonDiff diff;
  collect_json_diff(before, after, "", diff.entries);
  return diff;
}

SlotsDiff compute_slots_diff(
    const absl::flat_hash_map<std::string, std::vector<std::string>> &before,
    const absl::flat_hash_map<std::string, std::vector<std::string>> &after) {
  SlotsDiff diff;
  for (const auto &[k, v] : after) {
    auto it = before.find(k);
    if (it == before.end()) {
      diff.added.push_back(k);
    } else if (it->second != v) {
      diff.changed.push_back(k);
    }
  }
  for (const auto &[k, _] : before) {
    if (!after.contains(k)) {
      diff.removed.push_back(k);
    }
  }
  return diff;
}

NodeSummary summarize_node(Node node, size_t max_text_len) {
  NodeSummary sum;
  sum.valid = node.valid();
  if (!sum.valid) {
    return sum;
  }
  sum.tag = node.TagName().value_or("");
  sum.id = node.Attribute("id").value_or("");
  sum.classes = node.Attribute("class").value_or("");
  sum.child_count = node.Children().size();
  if (auto txt = node.OwnText(); txt && !txt->empty()) {
    sum.text_preview = truncate_str(*txt, max_text_len);
  } else if (auto full = node.Text(); full && !full->empty()) {
    sum.text_preview = truncate_str(*full, max_text_len);
  }
  return sum;
}

std::string_view TraceNode::kind_name(Kind k) noexcept {
  switch (k) {
  case Kind::ScraperRun:
    return "ScraperRun";
  case Kind::ExtractorPass:
    return "ExtractorPass";
  case Kind::FinalizePass:
    return "FinalizePass";
  case Kind::NodeMatch:
    return "NodeMatch";
  case Kind::StepExec:
    return "StepExec";
  case Kind::Branch:
    return "Branch";
  case Kind::Guard:
    return "Guard";
  case Kind::Assertion:
    return "Assertion";
  case Kind::Breakpoint:
    return "Breakpoint";
  case Kind::DebugPrint:
    return "DebugPrint";
  }
  return "Unknown";
}

jsoncons::json TraceNode::to_json() const {
  jsoncons::json j = jsoncons::json::object();
  j["seq"] = seq;
  j["kind"] = std::string(kind_name(kind));
  j["name"] = name;
  if (!loc.empty()) {
    j["loc"] = loc.to_json();
  }
  if (node.valid) {
    j["node"] = node.to_json();
  }
  j["duration_ns"] = duration_ns;
  if (skipped) {
    j["skipped"] = true;
  }
  if (aborted) {
    j["aborted"] = true;
  }
  if (!error.empty()) {
    j["error"] = error;
  }
  if (!values_diff.empty()) {
    j["values_diff"] = values_diff.to_json();
  }
  if (!dict_diff.empty()) {
    j["dict_diff"] = dict_diff.to_json();
  }
  if (!slots_diff.empty()) {
    j["slots_diff"] = slots_diff.to_json();
  }
  if (!children.empty()) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &c : children) {
      arr.push_back(c.to_json());
    }
    j["children"] = std::move(arr);
  }
  return j;
}

jsoncons::json StepTraceReport::to_json() const {
  jsoncons::json j = jsoncons::json::object();
  j["total_steps"] = total_steps;
  j["total_extractors"] = total_extractors;
  j["total_errors"] = total_errors;
  j["total_skips"] = total_skips;
  j["total_aborts"] = total_aborts;
  j["total_duration_ns"] = total_duration_ns;
  j["dropped_nodes"] = dropped_nodes;
  j["root"] = root.to_json();
  return j;
}

std::string StepTraceReport::to_pretty_text(bool) const {
  std::ostringstream os;
  os << "=== xsel2 Step Trace (" << total_steps << " steps, "
     << total_errors << " errors, " << total_skips << " skips, "
     << total_aborts << " aborts, " << (total_duration_ns / 1000.0)
     << " us) ===\n";
  format_pretty_node(root, 0, os);
  return os.str();
}

void StepDebugSession::save_snapshot(std::string_view label,
                                     StateSnapshot snap) {
  snapshots_.insert_or_assign(std::string(label), std::move(snap));
}

const StateSnapshot *
StepDebugSession::get_snapshot(std::string_view label) const noexcept {
  auto it = snapshots_.find(label);
  return it != snapshots_.end() ? &it->second : nullptr;
}

void StepDebugSession::reset() {
  report_ = StepTraceReport{};
  report_.root.kind = TraceNode::Kind::ScraperRun;
  report_.root.name = "ScraperRun";
  stack_.clear();
  stack_.push_back(&report_.root);
  snapshots_.clear();
  next_seq_ = 1;
  node_count_ = 1;
  trace_active_ = true;
  step_mode_ = config_.step_by_step;
  step_over_depth_ = -1;
}

TraceNode *StepDebugSession::push_node(TraceNode::Kind kind, std::string name,
                                       const StepSourceLoc &loc,
                                       const NodeSummary &node_sum) {
  if (stack_.empty()) {
    stack_.push_back(&report_.root);
  }
  if (node_count_ >= config_.max_nodes) {
    ++report_.dropped_nodes;
    return nullptr;
  }
  TraceNode tn;
  tn.seq = next_seq_++;
  tn.kind = kind;
  tn.name = std::move(name);
  tn.loc = loc;
  tn.node = node_sum;
  ++node_count_;

  TraceNode *parent = stack_.back();
  parent->children.push_back(std::move(tn));
  TraceNode *ptr = &parent->children.back();
  stack_.push_back(ptr);
  if (sink_) {
    sink_->on_enter(*ptr);
  }
  return ptr;
}

void StepDebugSession::pop_node(TraceNode *expected, uint64_t duration_ns) {
  if (expected == nullptr || stack_.empty() || stack_.back() != expected) {
    return;
  }
  expected->duration_ns = duration_ns;
  if (sink_) {
    if (!expected->error.empty()) {
      sink_->on_error(*expected);
    }
    sink_->on_exit(*expected);
  }
  stack_.pop_back();
}

void StepDebugSession::record_event(TraceNode event) {
  if (!trace_active_ || !config_.enabled) {
    return;
  }
  if (stack_.empty()) {
    stack_.push_back(&report_.root);
  }
  if (node_count_ >= config_.max_nodes) {
    ++report_.dropped_nodes;
    return;
  }
  event.seq = next_seq_++;
  ++node_count_;
  stack_.back()->children.push_back(std::move(event));
  const TraceNode &stored = stack_.back()->children.back();
  if (sink_) {
    sink_->on_enter(stored);
    sink_->on_exit(stored);
  }
}

#ifdef XSEL_ENABLE_DEBUG_TRACE
void *StepDebugSession::on_extractor_enter(std::string_view name,
                                           size_t match_count) {
  if (!trace_active_ || !config_.enabled) {
    return nullptr;
  }
  ++report_.total_extractors;
  std::string label = name.empty() ? "<root>" : std::string(name);
  if (match_count == 0) {
    label += " (0 matches)";
  } else if (match_count > 1) {
    label += " (" + std::to_string(match_count) + " matches)";
  }
  return push_node(TraceNode::Kind::ExtractorPass, std::move(label));
}

void StepDebugSession::on_extractor_exit(void *token, uint64_t duration_ns) {
  pop_node(static_cast<TraceNode *>(token), duration_ns);
}

void *StepDebugSession::on_node_enter(size_t index, Node node) {
  if (!trace_active_ || !config_.enabled) {
    return nullptr;
  }
  return push_node(TraceNode::Kind::NodeMatch, "#" + std::to_string(index), {},
                   summarize_node(node));
}

void StepDebugSession::on_node_exit(void *token, uint64_t duration_ns,
                                    bool skipped, bool aborted) {
  auto *tn = static_cast<TraceNode *>(token);
  if (tn != nullptr) {
    tn->skipped = skipped;
    tn->aborted = aborted;
  }
  pop_node(tn, duration_ns);
}

void *StepDebugSession::on_finalize_enter() {
  if (!trace_active_ || !config_.enabled) {
    return nullptr;
  }
  return push_node(TraceNode::Kind::FinalizePass, "finalize");
}

void StepDebugSession::on_finalize_exit(void *token, uint64_t duration_ns) {
  pop_node(static_cast<TraceNode *>(token), duration_ns);
}
#endif

bool StepDebugSession::should_break(std::string_view step_name,
                                    const StepSourceLoc &loc,
                                    bool is_explicit_bp) const {
  if (!hook_) {
    return false;
  }
  if (is_explicit_bp) {
    return true;
  }
  if (step_mode_) {
    if (step_over_depth_ < 0 ||
        static_cast<int>(stack_.size()) <= step_over_depth_) {
      return true;
    }
  }
  if (loc.line > 0 &&
      std::find(config_.break_lines.begin(), config_.break_lines.end(),
                loc.line) != config_.break_lines.end()) {
    return true;
  }
  if (!loc.label.empty() &&
      std::find(config_.break_labels.begin(), config_.break_labels.end(),
                loc.label) != config_.break_labels.end()) {
    return true;
  }
  if (!step_name.empty() &&
      std::find(config_.break_steps.begin(), config_.break_steps.end(),
                step_name) != config_.break_steps.end()) {
    return true;
  }
  return false;
}

BreakpointAction StepDebugSession::trigger_break(
    std::string_view name, const StepSourceLoc &loc, Node node,
    const std::vector<std::string> &values, const jsoncons::json &dict,
    const scraper::ExecutionContext &ctx) {
  if (!hook_) {
    return BreakpointAction::Continue;
  }
  StepBreakpointView view;
  view.name = std::string(name);
  view.loc = loc;
  view.node = summarize_node(node);
  view.values = &values;
  view.dict = &dict;
  view.slots = &ctx.slots;
  for (const TraceNode *n : stack_) {
    view.call_stack.push_back(n->name);
  }

  const BreakpointAction act = hook_->on_break(view);
  switch (act) {
  case BreakpointAction::Continue:
    step_mode_ = false;
    step_over_depth_ = -1;
    break;
  case BreakpointAction::StepNext:
    step_mode_ = true;
    step_over_depth_ = static_cast<int>(stack_.size());
    break;
  case BreakpointAction::StepInto:
    step_mode_ = true;
    step_over_depth_ = -1;
    break;
  case BreakpointAction::Abort:
    step_mode_ = false;
    step_over_depth_ = -1;
    break;
  }
  return act;
}

void StepDebugSession::run(scraper::Scraper &sc, Document &doc,
                           jsoncons::json &out, std::string_view error_prefix) {
  reset();
  scraper::ExtractionOptions opts;
  opts.error_policy = sc.error_policy();
  opts.step_debug = this;
#ifdef XSEL_ENABLE_DEBUG_TRACE
  opts.step_observer = this;
#endif

  const auto t0 = Clock::now();
  sc.scrape_document(doc, out, error_prefix, std::cerr, opts);
  const auto dur = static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0)
          .count());
  report_.total_duration_ns = dur;
  report_.root.duration_ns = dur;
}

DslDebugParseResult DslDebugParser::parse(const std::string &dsl_source,
                                          std::string_view filename) {
  DslDebugParseResult res;
  scraper::dsl::DslParser parser;
  LocCollectorObserver obs(filename, res.loc_map);
  parser.set_observer(&obs);
  res.scrapers = parser.parse(dsl_source);
  return res;
}

DslDebugParseResult DslDebugParser::parse_file(const std::string &filepath) {
  DslDebugParseResult res;
  scraper::dsl::DslParser parser;
  LocCollectorObserver obs(filepath, res.loc_map);
  parser.set_observer(&obs);
  res.scrapers = parser.parse_file(filepath);
  return res;
}

void ScraperInstrumenter::instrument_steps(
    std::vector<std::shared_ptr<scraper::Step>> &steps,
    StepDebugSession &session, const SourceLocMap *loc_map) {
  for (auto &step : steps) {
    if (!step) {
      continue;
    }
    if (dynamic_cast<DebugWrapperStep *>(step.get()) != nullptr) {
      continue;
    }

    if (auto *tee = dynamic_cast<scraper::TeeStep *>(step.get())) {
      auto inner_steps = tee->steps();
      instrument_steps(inner_steps, session, loc_map);
      tee->set_steps(std::move(inner_steps));
    } else if (auto *cond =
                   dynamic_cast<scraper::ConditionalStep *>(step.get())) {
      auto inner_steps = cond->steps();
      instrument_steps(inner_steps, session, loc_map);
      cond->set_steps(std::move(inner_steps));
    } else if (auto *sub =
                   dynamic_cast<scraper::SubExtractStep *>(step.get())) {
      if (sub->extractor()) {
        auto inner_steps = sub->extractor()->steps();
        instrument_steps(inner_steps, session, loc_map);
        sub->extractor()->set_steps(std::move(inner_steps));
      }
    }

    StepSourceLoc loc;
    std::string name = infer_step_name(step.get(), loc_map, loc);
    const TraceNode::Kind kind = infer_step_kind(step.get());
    step = std::make_shared<DebugWrapperStep>(std::move(step), &session,
                                              std::move(name), std::move(loc),
                                              kind);
  }
}

void ScraperInstrumenter::instrument(scraper::Scraper &sc,
                                     StepDebugSession &session,
                                     const SourceLocMap *loc_map) {
  auto exts = sc.get_extractors();
  for (auto &ext : exts) {
    if (!ext) {
      continue;
    }
    auto steps = ext->steps();
    instrument_steps(steps, session, loc_map);
    ext->set_steps(std::move(steps));
  }
  sc.set_extractors(std::move(exts));

  auto fin = sc.get_finalize_steps();
  instrument_steps(fin, session, loc_map);
  sc.set_finalize_steps(std::move(fin));
}

} // namespace xsel_debug
