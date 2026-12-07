#pragma once

#include "scraper/step.hpp"
#include "xsel_debug/step_trace.hpp"
#include <iostream>
#include <re2/re2.h>
#include <string>
#include <string_view>
#include <vector>

namespace xsel_debug {

/// Registers enhanced `debug` and all xsel_debug DSL steps (`trace`, `trace_on`,
/// `trace_off`, `inspect_node`, `dump_slots`, `snapshot`, `diff`, `breakpoint`,
/// `assert_not_empty`, `assert_match`, `assert_key`) via
/// `scraper::dsl::register_external_dsl_step`. Idempotent.
void register_debug_dsl_steps();

class EnhancedDebugStep final : public scraper::ContextAwareStep {
public:
  EnhancedDebugStep(std::string_view prefix = "DEBUG: ",
                    bool print_dict = false, bool print_node = false,
                    bool print_slots = false, bool print_loc = false,
                    std::ostream &out = std::cerr)
      : prefix_(prefix), print_dict_(print_dict), print_node_(print_node),
        print_slots_(print_slots), print_loc_(print_loc), out_(out) {}

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  std::string prefix_;
  bool print_dict_;
  bool print_node_;
  bool print_slots_;
  bool print_loc_;
  std::ostream &out_;
};

class TraceControlStep final : public scraper::ContextAwareStep {
public:
  enum class Mode { Marker, Enable, Disable };

  TraceControlStep(Mode mode, std::string_view label = "")
      : mode_(mode), label_(label) {}

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  Mode mode_;
  std::string label_;
};

class InspectNodeStep final : public scraper::ContextAwareStep {
public:
  InspectNodeStep(std::string_view prefix = "NODE", int depth = 1,
                  bool attrs = true, bool text = true,
                  std::ostream &out = std::cerr)
      : prefix_(prefix), depth_(depth), attrs_(attrs), text_(text), out_(out) {}

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  std::string prefix_;
  int depth_;
  bool attrs_;
  bool text_;
  std::ostream &out_;
};

class DumpSlotsStep final : public scraper::ContextAwareStep {
public:
  DumpSlotsStep(std::string_view prefix = "SLOTS",
                std::vector<std::string> keys = {},
                std::ostream &out = std::cerr)
      : prefix_(prefix), keys_(std::move(keys)), out_(out) {}

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  std::string prefix_;
  std::vector<std::string> keys_;
  std::ostream &out_;
};

class SnapshotStep final : public scraper::ContextAwareStep {
public:
  explicit SnapshotStep(std::string_view label = "default") : label_(label) {}

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  std::string label_;
};

class DiffStep final : public scraper::ContextAwareStep {
public:
  DiffStep(std::string_view label = "default", std::string_view prefix = "",
           std::ostream &out = std::cerr)
      : label_(label), prefix_(prefix), out_(out) {}

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  std::string label_;
  std::string prefix_;
  std::ostream &out_;
};

class BreakpointStep final : public scraper::ContextAwareStep {
public:
  BreakpointStep(std::string_view label = "", std::string_view condition = "")
      : label_(label), condition_(condition) {}

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  std::string label_;
  std::string condition_;
};

class AssertStep final : public scraper::ContextAwareStep {
public:
  enum class Mode { NotEmpty, Match, Key };

  static std::shared_ptr<AssertStep>
  make_not_empty(std::string_view message = "");
  static std::shared_ptr<AssertStep>
  make_match(std::string_view pattern, std::string_view message = "");
  static std::shared_ptr<AssertStep>
  make_key(std::string_view key, std::string_view message = "");

  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             scraper::ExecutionContext &ctx) override;

private:
  Mode mode_;
  std::string arg_;
  std::string message_;
  std::shared_ptr<re2::RE2> regex_;

  AssertStep(Mode mode, std::string arg, std::string message,
             std::shared_ptr<re2::RE2> regex = nullptr)
      : mode_(mode), arg_(std::move(arg)), message_(std::move(message)),
        regex_(std::move(regex)) {}
};

} // namespace xsel_debug
