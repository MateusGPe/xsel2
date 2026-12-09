#include "xsel_debug/debug_steps.hpp"
#include "scraper/dsl/step_registry.hpp"
#include "scraper/dsl/value.hpp"
#include <algorithm>
#include <iomanip>
#include <mutex>
#include <stdexcept>

namespace xsel_debug {

namespace {

bool is_whitespace_only(std::string_view s) noexcept {
  return std::all_of(s.begin(), s.end(), [](unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
  });
}

void print_slots_stream(
    std::ostream &out,
    const absl::flat_hash_map<std::string, std::vector<std::string>> &slots,
    const std::vector<std::string> &filter) {
  out << "Slots (" << slots.size() << "):\n";
  for (const auto &[k, vals] : slots) {
    if (!filter.empty() &&
        std::find(filter.begin(), filter.end(), k) == filter.end()) {
      continue;
    }
    out << "  " << k << ": [";
    for (size_t i = 0; i < vals.size(); ++i) {
      if (i > 0) {
        out << ", ";
      }
      out << std::quoted(vals[i]);
    }
    out << "]\n";
  }
}

void emit_session_event(scraper::ExecutionContext &ctx, TraceNode::Kind kind,
                        std::string name, Node node = Node(nullptr)) {
  if (auto *session = StepDebugSession::from_ctx(ctx)) {
    TraceNode ev;
    ev.kind = kind;
    ev.name = std::move(name);
    if (node.valid()) {
      ev.node = summarize_node(node);
    }
    session->record_event(std::move(ev));
  }
}

bool eval_bp_condition(std::string_view cond,
                       const std::vector<std::string> &values,
                       const jsoncons::json &dict) {
  if (cond.empty() || cond == "always") {
    return true;
  }
  if (cond == "empty") {
    return std::all_of(values.begin(), values.end(), is_whitespace_only);
  }
  if (cond == "non_empty") {
    return std::any_of(values.begin(), values.end(),
                       [](const std::string &v) { return !is_whitespace_only(v); });
  }
  if (cond == "dict_empty") {
    return dict.is_null() || dict.empty();
  }
  return true;
}

} // namespace

void EnhancedDebugStep::apply(Node node, std::vector<std::string> &values,
                              jsoncons::json &dict,
                              scraper::ExecutionContext &ctx) {
  out_ << "--- " << prefix_ << " ---\n";
  out_ << "Values (" << values.size() << "):\n";
  for (size_t i = 0; i < values.size(); ++i) {
    out_ << "  [" << i << "]: " << std::quoted(values[i]) << '\n';
  }
  if (print_dict_) {
    out_ << "Dict:\n" << jsoncons::pretty_print(dict) << '\n';
  }
  if (print_node_ && node.valid()) {
    const auto sum = summarize_node(node, 160);
    out_ << "Node: <" << sum.tag;
    if (!sum.id.empty()) {
      out_ << " id=" << std::quoted(sum.id);
    }
    if (!sum.classes.empty()) {
      out_ << " class=" << std::quoted(sum.classes);
    }
    out_ << "> (children=" << sum.child_count << ")\n";
    out_ << "  Text: " << std::quoted(node.Text().value_or("<no text>")) << '\n';
    out_ << "  OwnText: "
         << std::quoted(node.OwnText().value_or("<no own text>")) << '\n';
  }
  if (print_slots_) {
    print_slots_stream(out_, ctx.slots, {});
  }
  if (print_loc_) {
    out_ << "Loc: (active_session="
         << (StepDebugSession::from_ctx(ctx) != nullptr ? "yes" : "no")
         << ")\n";
  }
  out_ << "--- END " << prefix_ << " ---" << std::endl;
  emit_session_event(ctx, TraceNode::Kind::DebugPrint, "debug:" + prefix_, node);
}

void TraceControlStep::apply(Node, std::vector<std::string> &, jsoncons::json &,
                             scraper::ExecutionContext &ctx) {
  auto *session = StepDebugSession::from_ctx(ctx);
  if (session == nullptr) {
    return;
  }
  switch (mode_) {
  case Mode::Enable:
    session->set_trace_active(true);
    break;
  case Mode::Disable:
    session->set_trace_active(false);
    break;
  case Mode::Marker:
    emit_session_event(ctx, TraceNode::Kind::DebugPrint,
                       label_.empty() ? "trace" : "trace:" + label_);
    break;
  }
}

void InspectNodeStep::apply(Node node, std::vector<std::string> &,
                            jsoncons::json &, scraper::ExecutionContext &ctx) {
  const auto sum = summarize_node(node, 160);
  out_ << "[" << prefix_ << "] ";
  if (!sum.valid) {
    out_ << "<invalid node>\n";
  } else {
    out_ << "<" << sum.tag;
    if (attrs_) {
      if (!sum.id.empty()) {
        out_ << " id=" << std::quoted(sum.id);
      }
      if (!sum.classes.empty()) {
        out_ << " class=" << std::quoted(sum.classes);
      }
    }
    out_ << "> children=" << sum.child_count;
    if (text_ && !sum.text_preview.empty()) {
      out_ << " text=" << std::quoted(sum.text_preview);
    }
    out_ << '\n';
    if (depth_ > 1) {
      int count = 0;
      for (const auto &child : node.Children()) {
        if (count++ >= 8) {
          out_ << "  ...\n";
          break;
        }
        const auto csum = summarize_node(child, 60);
        out_ << "  child <" << csum.tag << "> text="
             << std::quoted(csum.text_preview) << '\n';
      }
    }
  }
  emit_session_event(ctx, TraceNode::Kind::DebugPrint,
                     "inspect_node:" + prefix_, node);
}

void DumpSlotsStep::apply(Node, std::vector<std::string> &, jsoncons::json &,
                          scraper::ExecutionContext &ctx) {
  out_ << "--- " << prefix_ << " ---\n";
  print_slots_stream(out_, ctx.slots, keys_);
  emit_session_event(ctx, TraceNode::Kind::DebugPrint,
                     "dump_slots:" + prefix_);
}

void SnapshotStep::apply(Node, std::vector<std::string> &values,
                         jsoncons::json &dict,
                         scraper::ExecutionContext &ctx) {
  if (auto *session = StepDebugSession::from_ctx(ctx)) {
    session->save_snapshot(label_, StateSnapshot{values, dict, ctx.slots});
    emit_session_event(ctx, TraceNode::Kind::DebugPrint,
                       "snapshot:" + label_);
  }
}

void DiffStep::apply(Node, std::vector<std::string> &values,
                     jsoncons::json &dict, scraper::ExecutionContext &ctx) {
  auto *session = StepDebugSession::from_ctx(ctx);
  if (session == nullptr) {
    return;
  }
  const StateSnapshot *snap = session->get_snapshot(label_);
  if (snap == nullptr) {
    out_ << "[diff:" << label_ << "] snapshot not found\n";
    return;
  }
  const auto vdiff = compute_list_diff(snap->values, values);
  const auto ddiff = compute_json_diff(snap->dict, dict);
  const auto sdiff = compute_slots_diff(snap->slots, ctx.slots);

  const std::string tag = prefix_.empty() ? label_ : prefix_;
  out_ << "[diff:" << tag << "] values(+" << vdiff.added.size() << "/-"
       << vdiff.removed.size() << "/~" << vdiff.modified.size() << ") dict("
       << ddiff.entries.size() << " changes) slots(+" << sdiff.added.size()
       << "/-" << sdiff.removed.size() << "/~" << sdiff.changed.size()
       << ")\n";

  TraceNode ev;
  ev.kind = TraceNode::Kind::DebugPrint;
  ev.name = "diff:" + tag;
  ev.values_diff = vdiff;
  ev.dict_diff = ddiff;
  ev.slots_diff = sdiff;
  session->record_event(std::move(ev));
}

void BreakpointStep::apply(Node node, std::vector<std::string> &values,
                           jsoncons::json &dict,
                           scraper::ExecutionContext &ctx) {
  auto *session = StepDebugSession::from_ctx(ctx);
  if (session == nullptr) {
    return;
  }
  if (!eval_bp_condition(condition_, values, dict)) {
    return;
  }
  const std::string bp_name = label_.empty() ? "breakpoint" : label_;
  emit_session_event(ctx, TraceNode::Kind::Breakpoint, bp_name, node);
  if (session->should_break(bp_name, StepSourceLoc{}, true)) {
    if (session->trigger_break(bp_name, StepSourceLoc{}, node, values, dict,
                               ctx) == BreakpointAction::Abort) {
      ctx.abort_scraper = true;
    }
  }
}

std::shared_ptr<AssertStep>
AssertStep::make_not_empty(std::string_view message) {
  return std::shared_ptr<AssertStep>(
      new AssertStep(Mode::NotEmpty, "", std::string(message)));
}

std::shared_ptr<AssertStep>
AssertStep::make_match(std::string_view pattern, std::string_view message) {
  auto re = std::make_shared<re2::RE2>(std::string(pattern));
  if (!re->ok()) {
    throw std::runtime_error("assert_match: invalid regex pattern: " +
                             re->error());
  }
  return std::shared_ptr<AssertStep>(new AssertStep(
      Mode::Match, std::string(pattern), std::string(message), std::move(re)));
}

std::shared_ptr<AssertStep> AssertStep::make_key(std::string_view key,
                                                 std::string_view message) {
  return std::shared_ptr<AssertStep>(
      new AssertStep(Mode::Key, std::string(key), std::string(message)));
}

void AssertStep::apply(Node, std::vector<std::string> &values,
                       jsoncons::json &dict, scraper::ExecutionContext &ctx) {
  bool ok = false;
  std::string default_msg;
  switch (mode_) {
  case Mode::NotEmpty:
    ok = std::any_of(values.begin(), values.end(),
                     [](const std::string &v) { return !is_whitespace_only(v); });
    default_msg = "assert_not_empty failed: values is empty";
    break;
  case Mode::Match:
    ok = regex_ &&
         std::any_of(values.begin(), values.end(), [&](const std::string &v) {
           return RE2::PartialMatch(v, *regex_);
         });
    default_msg = "assert_match failed for pattern '" + arg_ + "'";
    break;
  case Mode::Key:
    ok = dict.is_object() && dict.contains(arg_) && !dict[arg_].is_null();
    default_msg = "assert_key failed: missing key '" + arg_ + "'";
    break;
  }

  if (!ok) {
    const std::string err = message_.empty() ? default_msg : message_;
    TraceNode ev;
    ev.kind = TraceNode::Kind::Assertion;
    ev.name = "assert";
    ev.error = err;
    if (auto *session = StepDebugSession::from_ctx(ctx)) {
      session->record_event(std::move(ev));
    }
    throw std::runtime_error(err);
  }
  emit_session_event(ctx, TraceNode::Kind::Assertion, "assert:ok");
}

void register_debug_dsl_steps() {
  static std::once_flag once;
  std::call_once(once, [] {
    using namespace scraper::dsl;
  register_external_dsl_step(
      "debug", [](scraper::ScraperBuilder &b, const DslArgList &args,
                  std::string_view) {
        b.AddStep(std::make_shared<EnhancedDebugStep>(
            opt_str(args, 0, "prefix", "DEBUG: "),
            opt_bool(args, 1, "print_dict", false),
            opt_bool(args, 2, "print_node", false),
            opt_bool(args, 3, "print_slots", false),
            opt_bool(args, 4, "print_loc", false)));
      });
  register_external_dsl_step(
      "trace", [](scraper::ScraperBuilder &b, const DslArgList &args,
                  std::string_view) {
        const std::string label = opt_str(args, 0, "label", "");
        const bool enabled = opt_bool(args, 1, "enabled", true);
        b.AddStep(std::make_shared<TraceControlStep>(
            enabled ? TraceControlStep::Mode::Marker
                    : TraceControlStep::Mode::Disable,
            label));
      });
  register_external_dsl_step(
      "trace_on",
      [](scraper::ScraperBuilder &b, const DslArgList &, std::string_view) {
        b.AddStep(std::make_shared<TraceControlStep>(
            TraceControlStep::Mode::Enable));
      });
  register_external_dsl_step(
      "trace_off",
      [](scraper::ScraperBuilder &b, const DslArgList &, std::string_view) {
        b.AddStep(std::make_shared<TraceControlStep>(
            TraceControlStep::Mode::Disable));
      });
  register_external_dsl_step(
      "inspect_node", [](scraper::ScraperBuilder &b, const DslArgList &args,
                         std::string_view) {
        b.AddStep(std::make_shared<InspectNodeStep>(
            opt_str(args, 0, "prefix", "NODE"), opt_int(args, 1, "depth", 1),
            opt_bool(args, 2, "attrs", true),
            opt_bool(args, 3, "text", true)));
      });
  register_external_dsl_step(
      "dump_slots", [](scraper::ScraperBuilder &b, const DslArgList &args,
                       std::string_view) {
        std::vector<std::string> keys;
        if (const DslValue *kv = find_arg(args, 1, "keys");
            kv && !kv->is_null()) {
          keys = as_str_list(*kv);
        }
        b.AddStep(std::make_shared<DumpSlotsStep>(
            opt_str(args, 0, "prefix", "SLOTS"), std::move(keys)));
      });
  register_external_dsl_step(
      "snapshot", [](scraper::ScraperBuilder &b, const DslArgList &args,
                     std::string_view) {
        b.AddStep(std::make_shared<SnapshotStep>(
            opt_str(args, 0, "label", "default")));
      });
  register_external_dsl_step(
      "diff", [](scraper::ScraperBuilder &b, const DslArgList &args,
                 std::string_view) {
        b.AddStep(std::make_shared<DiffStep>(
            opt_str(args, 0, "label", "default"),
            opt_str(args, 1, "prefix", "")));
      });
  register_external_dsl_step(
      "breakpoint", [](scraper::ScraperBuilder &b, const DslArgList &args,
                       std::string_view) {
        b.AddStep(std::make_shared<BreakpointStep>(
            opt_str(args, 0, "label", ""),
            opt_str(args, 1, "condition", "")));
      });
  register_external_dsl_step(
      "assert_not_empty",
      [](scraper::ScraperBuilder &b, const DslArgList &args, std::string_view) {
        b.AddStep(AssertStep::make_not_empty(opt_str(args, 0, "message", "")));
      });
  register_external_dsl_step(
      "assert_match", [](scraper::ScraperBuilder &b, const DslArgList &args,
                         std::string_view name) {
        const std::string pat =
            as_str(require_arg(args, 0, "pattern", name));
        b.AddStep(
            AssertStep::make_match(pat, opt_str(args, 1, "message", "")));
      });
  register_external_dsl_step(
      "assert_key", [](scraper::ScraperBuilder &b, const DslArgList &args,
                       std::string_view name) {
        const std::string key = as_str(require_arg(args, 0, "key", name));
        b.AddStep(AssertStep::make_key(key, opt_str(args, 1, "message", "")));
      });
  });
}

} // namespace xsel_debug
