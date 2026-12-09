#include "scraper/steps/js_steps.hpp"
#include "common/string_utils.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <stdexcept>

namespace scraper {

namespace {

bool is_js_mime_type(std::string_view raw) {
  const std::string trimmed = xsel::common::trim_ws(raw);
  if (trimmed.empty()) {
    return true;
  }
  const size_t semi = trimmed.find(';');
  const std::string mime = xsel::common::trim_ws(
      semi == std::string::npos
          ? std::string_view(trimmed)
          : std::string_view(trimmed).substr(0, semi));
  return absl::EqualsIgnoreCase(mime, "text/javascript") ||
         absl::EqualsIgnoreCase(mime, "application/javascript") ||
         absl::EqualsIgnoreCase(mime, "application/ecmascript") ||
         absl::EqualsIgnoreCase(mime, "text/ecmascript") ||
         absl::EqualsIgnoreCase(mime, "module");
}

} // namespace

ExecScriptsStep::ExecScriptsStep(std::string_view selector, bool ignore_errors)
    : ignore_errors_(ignore_errors) {
  if (!selector.empty()) {
    selector_ = SelectorParser::Create(std::string(selector));
    if (!selector_) {
      throw std::runtime_error("Failed to parse script selector: " +
                               std::string(selector));
    }
  }
}

void ExecScriptsStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &, ExecutionContext &ctx) {
  struct ScriptWork {
    std::string code;
    std::string fname;
    lxq::NativeNodePtr script_node = nullptr;
  };
  std::vector<ScriptWork> work;

  if (selector_ != nullptr && node.valid()) {
    QueryResult scripts = node.Find(selector_);
    for (const auto &sc : scripts) {
      if (auto src = sc.Attribute("src"); src.has_value() && !src->empty()) {
        continue;
      }
      if (auto type = sc.Attribute("type");
          type.has_value() && !is_js_mime_type(*type)) {
        continue;
      }
      if (auto text = sc.Text();
          text.has_value() && !xsel::common::trim_ws(*text).empty()) {
        work.push_back({*text, "<script>", sc.getRaw()});
      }
    }
  } else {
    for (const auto &v : values) {
      if (!xsel::common::trim_ws(v).empty()) {
        work.push_back({v, "<script_value>", nullptr});
      }
    }
  }

  if (work.empty()) {
    return;
  }

  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  js::JsSession *session = nullptr;
  try {
    session = &ctx.ensure_js_session(doc);
  } catch (...) {
    ctx.inc(&ExtractionMetrics::js_eval_errors);
    if (!ignore_errors_) {
      throw;
    }
    return;
  }

  for (const auto &item : work) {
    try {
      js::JsEvalBindings bindings;
      bindings.current_script = item.script_node;
      (void)session->eval(item.code, bindings, item.fname);
      ctx.inc(&ExtractionMetrics::js_scripts_executed);
    } catch (...) {
      ctx.inc(&ExtractionMetrics::js_eval_errors);
      if (!ignore_errors_) {
        throw;
      }
    }
  }

  try {
    session->flush_events();
  } catch (...) {
    ctx.inc(&ExtractionMetrics::js_eval_errors);
    if (!ignore_errors_) {
      throw;
    }
  }
}

void EvalJsStep::apply(Node node, std::vector<std::string> &values,
                       jsoncons::json &dict, ExecutionContext &ctx) {
  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  ctx.inc(&ExtractionMetrics::js_eval_attempts);
  js::JsEvalBindings bindings{node.valid() ? node.getRaw() : nullptr, &values,
                              &dict};

  js::JsEvalResult res;
  try {
    js::JsSession &session = ctx.ensure_js_session(doc);
    res = session.eval(code_, bindings, "<eval_js>");
  } catch (...) {
    ctx.inc(&ExtractionMetrics::js_eval_errors);
    throw;
  }

  if (!res.has_value) {
    return;
  }

  if (!key_.empty()) {
    xml_helpers::store_step_json(key_, std::move(res.value), insert_opts_,
                                 values, dict);
  } else {
    values.clear();
    if (res.value.is_array()) {
      for (const auto &item : res.value.array_range()) {
        values.push_back(xsel::common::json_to_string(item));
      }
    } else {
      values.push_back(xsel::common::json_to_string(res.value));
    }
  }
}

void JsMockStep::apply(Node node, std::vector<std::string> &, jsoncons::json &,
                       ExecutionContext &ctx) {
  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  ctx.ensure_js_session(doc).apply_mock(spec_);
}

void JsSpyStep::apply(Node node, std::vector<std::string> &, jsoncons::json &,
                      ExecutionContext &ctx) {
  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  ctx.ensure_js_session(doc).spy(path_);
}

namespace {

void emit_session_json(jsoncons::json payload, std::string_view key,
                       const InsertOptions &insert_opts,
                       std::vector<std::string> &values, jsoncons::json &dict) {
  if (!key.empty()) {
    xml_helpers::store_step_json(key, std::move(payload), insert_opts, values,
                                 dict);
  } else {
    values.clear();
    values.push_back(payload.to_string());
  }
}

} // namespace

void JsDebugStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &dict, ExecutionContext &ctx) {
  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  emit_session_json(ctx.ensure_js_session(doc).debug_report().to_json(), key_,
                    insert_opts_, values, dict);
}

void JsShimStateStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict, ExecutionContext &ctx) {
  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  emit_session_json(ctx.ensure_js_session(doc).shim_state().to_json(), key_,
                    insert_opts_, values, dict);
}

} // namespace scraper
