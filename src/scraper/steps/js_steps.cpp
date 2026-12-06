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

std::string json_to_value_string(const jsoncons::json &j) {
  if (j.is_string()) {
    return j.as<std::string>();
  }
  if (j.is_null()) {
    return "null";
  }
  std::string dumped;
  j.dump(dumped);
  return dumped;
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
  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  js::JsSession &session = ctx.ensure_js_session(doc);

  auto run_one = [&](std::string_view code, std::string_view fname) {
    if (xsel::common::trim_ws(code).empty()) {
      return;
    }
    try {
      (void)session.eval(code, {}, fname);
      ctx.inc(&ExtractionMetrics::js_scripts_executed);
    } catch (...) {
      ctx.inc(&ExtractionMetrics::js_eval_errors);
      if (!ignore_errors_) {
        throw;
      }
    }
  };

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
      if (auto text = sc.Text(); text.has_value()) {
        run_one(*text, "<script>");
      }
    }
  } else {
    for (const auto &v : values) {
      run_one(v, "<script_value>");
    }
  }

  try {
    session.flush_events();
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
  js::JsSession &session = ctx.ensure_js_session(doc);

  ctx.inc(&ExtractionMetrics::js_eval_attempts);
  js::JsEvalBindings bindings{node.valid() ? node.getRaw() : nullptr, &values,
                              &dict};

  js::JsEvalResult res;
  try {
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
        values.push_back(json_to_value_string(item));
      }
    } else {
      values.push_back(json_to_value_string(res.value));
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

void JsDebugStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &dict, ExecutionContext &ctx) {
  lxq::NativeDocPtr doc =
      node.valid() ? lxq::dom::ownerDoc(node.getRaw()) : nullptr;
  jsoncons::json report = ctx.ensure_js_session(doc).debug_report().to_json();
  if (!key_.empty()) {
    xml_helpers::store_step_json(key_, std::move(report), insert_opts_, values,
                                 dict);
  } else {
    values.clear();
    values.push_back(report.to_string());
  }
}

} // namespace scraper
