#pragma once

#include "xsel_debug/step_trace.hpp"
#include <iostream>

namespace xsel_debug {

class CliStepDebugger final : public StepDebugHook {
public:
  CliStepDebugger(std::istream &in = std::cin, std::ostream &out = std::cerr)
      : in_(in), out_(out) {}

  BreakpointAction on_break(const StepBreakpointView &view) override;

private:
  std::istream &in_;
  std::ostream &out_;

  void print_state(std::string_view what, const StepBreakpointView &view) const;
};

} // namespace xsel_debug
