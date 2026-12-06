#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <lxml2-query.h>
#include <string>
#include <string_view>

namespace scraper {

/**
 * Executes inline `<script>` elements (or `values` if `selector` is empty)
 * inside the per-document sandboxed JsSession, then flushes queued
 * DOMContentLoaded/load/timer/microtask callbacks.
 */
class ExecScriptsStep final : public ContextAwareStep {
public:
  explicit ExecScriptsStep(std::string_view selector = "script",
                           bool ignore_errors = false);

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  SelectorPtr selector_;
  bool ignore_errors_;
};

/**
 * Evaluates a JavaScript expression/snippet with `node`, `document`, `values`,
 * and `dict` bound in scope. Stores non-undefined return values into `dict[key]`
 * (or updates `values` when `key` is empty).
 */
class EvalJsStep final : public ContextAwareStep {
public:
  explicit EvalJsStep(std::string_view code, std::string_view key = "",
                      InsertOptions insert_opts = {})
      : code_(code), key_(key), insert_opts_(insert_opts) {}

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::string code_;
  std::string key_;
  InsertOptions insert_opts_;
};

} // namespace scraper
