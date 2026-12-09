#include "xsel_debug/cli_stepper.hpp"
#include <iomanip>
#include <sstream>
#include <string>

namespace xsel_debug {

void CliStepDebugger::print_state(std::string_view what,
                                  const StepBreakpointView &view) const {
  if (what == "values" || what == "all") {
    out_ << "Values (" << (view.values ? view.values->size() : 0) << "):\n";
    if (view.values) {
      for (size_t i = 0; i < view.values->size(); ++i) {
        out_ << "  [" << i << "]: " << std::quoted((*view.values)[i]) << '\n';
      }
    }
  }
  if (what == "dict" || what == "all") {
    out_ << "Dict:\n";
    if (view.dict) {
      out_ << jsoncons::pretty_print(*view.dict) << '\n';
    } else {
      out_ << "null\n";
    }
  }
  if (what == "slots" || what == "all") {
    out_ << "Slots (" << (view.slots ? view.slots->size() : 0) << "):\n";
    if (view.slots) {
      for (const auto &[k, vals] : *view.slots) {
        out_ << "  " << k << ": " << vals.size() << " item(s)\n";
      }
    }
  }
  if (what == "node" || what == "all") {
    out_ << "Node: " << jsoncons::pretty_print(view.node.to_json()) << '\n';
  }
  if (what == "loc" || what == "all") {
    out_ << "Loc: " << view.loc.file << ":" << view.loc.line << ":"
         << view.loc.column << '\n';
  }
  if (what != "values" && what != "dict" && what != "slots" && what != "node" &&
      what != "loc" && what != "all") {
    out_ << "Unknown inspect target: " << what << '\n';
  }
}

BreakpointAction CliStepDebugger::on_break(const StepBreakpointView &view) {
  out_ << "\n[break] " << view.name;
  if (view.loc.line > 0) {
    out_ << " @" << view.loc.line << ":" << view.loc.column;
  }
  out_ << '\n';

  std::string line;
  while (true) {
    out_ << "dbg> " << std::flush;
    if (!std::getline(in_, line)) {
      return BreakpointAction::Continue;
    }
    std::istringstream iss(line);
    std::string cmd;
    iss >> cmd;
    if (cmd.empty() || cmd == "n" || cmd == "next") {
      return BreakpointAction::StepNext;
    }
    if (cmd == "s" || cmd == "step") {
      return BreakpointAction::StepInto;
    }
    if (cmd == "c" || cmd == "continue") {
      return BreakpointAction::Continue;
    }
    if (cmd == "q" || cmd == "quit") {
      return BreakpointAction::Abort;
    }
    if (cmd == "bt" || cmd == "backtrace") {
      for (size_t i = 0; i < view.call_stack.size(); ++i) {
        out_ << "  #" << i << " " << view.call_stack[i] << '\n';
      }
      continue;
    }
    if (cmd == "p" || cmd == "print") {
      std::string target;
      iss >> target;
      if (target.empty()) {
        target = "all";
      }
      print_state(target, view);
      continue;
    }
    if (cmd == "h" || cmd == "help") {
      out_ << "Commands: n(ext), s(tep), c(ontinue), p [values|dict|slots|node|loc|all], bt, q(uit)\n";
      continue;
    }
    out_ << "Unknown command '" << cmd << "'. Type 'h' for help.\n";
  }
}

} // namespace xsel_debug
