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

/// Applies a data-driven JsMockSpec to the document's JsSession.
class JsMockStep final : public ContextAwareStep {
public:
  explicit JsMockStep(js::JsMockSpec spec) : spec_(std::move(spec)) {}

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  js::JsMockSpec spec_;
};

/// Installs a call spy on a dotted JS path in the document's JsSession.
class JsSpyStep final : public ContextAwareStep {
public:
  explicit JsSpyStep(std::string_view path) : path_(path) {}

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::string path_;
};

/// Emits the JsSession's debug_report() JSON into `dict[key]` (or `values`).
class JsDebugStep final : public ContextAwareStep {
public:
  explicit JsDebugStep(std::string_view key = "", InsertOptions insert_opts = {})
      : key_(key), insert_opts_(insert_opts) {}

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::string key_;
  InsertOptions insert_opts_;
};

/// Emits the JsSession's shim_state() JSON into `dict[key]` (or `values`).
class JsShimStateStep final : public ContextAwareStep {
public:
  explicit JsShimStateStep(std::string_view key = "",
                           InsertOptions insert_opts = {})
      : key_(key), insert_opts_(insert_opts) {}

  using ContextAwareStep::apply;
  void apply(Node node, std::vector<std::string> &values, jsoncons::json &dict,
             ExecutionContext &ctx) override;

private:
  std::string key_;
  InsertOptions insert_opts_;
};

} // namespace scraper
