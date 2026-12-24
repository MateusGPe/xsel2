#include "python/bindings_internal.hpp"
#include <absl/strings/match.h>
#include <iostream>
#include <pybind11/stl.h>
#include <string_view>

namespace xsel::python {

namespace {

class PyBlockContext {
public:
  enum class Kind {
    Tee,
    Each,
    WhenExists,
    UnlessExists,
    WhenMatch,
    Finalize,
  };

  PyBlockContext(py::object parent_obj, ScraperPy &parent, Kind kind,
                 std::string arg1 = "", std::string arg2 = "",
                 bool negate = false,
                 std::optional<std::string> flags = std::nullopt)
      : parent_obj_(std::move(parent_obj)), parent_(&parent), kind_(kind),
        arg1_(std::move(arg1)), arg2_(std::move(arg2)), negate_(negate),
        flags_(std::move(flags)), sub_(std::make_shared<ScraperPy>()) {
    sub_->set_in_block(kind_ != Kind::Finalize);
  }

  std::shared_ptr<ScraperPy> enter() { return sub_; }

  bool exit(const py::object &exc_type, const py::object & /*exc_val*/,
            const py::object & /*exc_tb*/) {
    if (exc_type.is_none()) {
      commit();
    }
    return false;
  }

  void commit() {
    if (committed_) {
      return;
    }

    const auto &exts = sub_->get_extractors();
    if (exts.size() > 1) {
      throw std::runtime_error(
          "Cannot call select() inside a block (use find() or each() instead).");
    }
    committed_ = true;

    std::vector<std::shared_ptr<scraper::Step>> steps;
    if (!exts.empty() && exts.front()) {
      const auto &ext_steps = exts.front()->steps();
      steps.insert(steps.end(), ext_steps.begin(), ext_steps.end());
    }
    const auto &fin_steps = sub_->get_finalize_steps();
    steps.insert(steps.end(), fin_steps.begin(), fin_steps.end());

    switch (kind_) {
    case Kind::Tee:
      parent_->Tee(std::move(steps));
      break;
    case Kind::Each:
      parent_->Each(arg1_, arg2_, std::move(steps));
      break;
    case Kind::WhenExists:
      parent_->WhenExists(arg1_, std::move(steps), negate_);
      break;
    case Kind::UnlessExists:
      parent_->UnlessExists(arg1_, std::move(steps));
      break;
    case Kind::WhenMatch:
      parent_->WhenMatch(arg1_, std::move(steps), negate_, flags_);
      break;
    case Kind::Finalize:
      parent_->Finalize(std::move(steps));
      break;
    }
  }

private:
  py::object parent_obj_;
  ScraperPy *parent_;
  Kind kind_;
  std::string arg1_;
  std::string arg2_;
  bool negate_;
  std::optional<std::string> flags_;
  std::shared_ptr<ScraperPy> sub_;
  bool committed_ = false;
};

py::object run_or_open_block(const py::object &self_obj,
                             PyBlockContext::Kind kind, const py::object &fn,
                             std::string arg1 = "", std::string arg2 = "",
                             bool negate = false,
                             std::optional<std::string> flags = std::nullopt) {
  auto &self = self_obj.cast<ScraperPy &>();
  auto ctx = std::make_unique<PyBlockContext>(
      self_obj, self, kind, std::move(arg1), std::move(arg2), negate,
      std::move(flags));
  if (fn.is_none()) {
    return py::cast(std::move(ctx));
  }
  if (!PyCallable_Check(fn.ptr())) {
    throw py::type_error("Block callback must be callable");
  }
  fn(py::cast(ctx->enter()));
  ctx->commit();
  return self_obj;
}

std::vector<std::string> py_str_or_list(const py::object &obj) {
  if (obj.is_none()) {
    return {};
  }
  if (py::isinstance<py::dict>(obj)) {
    throw py::type_error("Expected str or sequence of str, not dict");
  }
  if (py::isinstance<py::str>(obj)) {
    return {obj.cast<std::string>()};
  }
  return obj.cast<std::vector<std::string>>();
}

std::vector<std::string> py_attr_list(const py::object &obj) {
  if (obj.is_none()) {
    return {};
  }
  if (py::isinstance<py::dict>(obj)) {
    throw py::type_error("Expected str or sequence of str, not dict");
  }
  if (py::isinstance<py::str>(obj)) {
    std::string s = obj.cast<std::string>();
    if (s.empty()) {
      return {};
    }
    return {std::move(s)};
  }
  return obj.cast<std::vector<std::string>>();
}

scraper::QueryAllStep::Type py_parse_value_type(const py::object &obj) {
  if (py::isinstance<scraper::QueryAllStep::Type>(obj)) {
    return obj.cast<scraper::QueryAllStep::Type>();
  }
  return scraper::parse_query_value_type(obj.cast<std::string>());
}

template <bool IsAll>
ScraperPy &py_apply_find(ScraperPy &self, const std::string &sel,
                         const py::object &type_obj, const py::object &attr,
                         bool squish, bool required) {
  std::vector<std::string> attrs = py_attr_list(attr);
  const scraper::QueryAllStep::Type type =
      !type_obj.is_none()
          ? py_parse_value_type(type_obj)
          : (attrs.empty() ? scraper::QueryAllStep::Type::Text
                           : scraper::QueryAllStep::Type::Attribute);
  if constexpr (IsAll) {
    return self.FindAll(sel, type, std::move(attrs), squish, required);
  } else {
    return self.Find(sel, type, std::move(attrs), squish, required);
  }
}

std::optional<jsoncons::json> py_optional_json(const py::object &obj) {
  if (obj.is_none()) {
    return std::nullopt;
  }
  return xsel::python::python_to_json(obj);
}

xsel::query::CsvOptions make_csv_options(bool assume_header,
                                         const std::string &delimiter,
                                         bool trim) {
  if (delimiter.size() != 1) {
    throw std::invalid_argument(
        "CSV delimiter must be a single character");
  }
  xsel::query::CsvOptions opts;
  opts.assume_header = assume_header;
  opts.delimiter = delimiter[0];
  opts.trim = trim;
  return opts;
}

ScraperPy &py_apply_extract_fields(ScraperPy &self, const py::dict &spec,
                                   bool allow_empty) {
  std::vector<scraper::FieldSpec> specs;
  specs.reserve(spec.size());
  for (const auto &item : spec) {
    scraper::FieldSpec fs;
    fs.key = item.first.cast<std::string>();
    if (!py::isinstance<py::dict>(item.second)) {
      fs.selector_str = item.second.cast<std::string>();
      specs.push_back(std::move(fs));
      continue;
    }
    py::dict d = item.second.cast<py::dict>();
    bool has_sel = false;
    bool has_type = false;
    bool has_attr = false;
    for (const auto &kv : d) {
      const std::string fk = kv.first.cast<std::string>();
      py::object fv = py::reinterpret_borrow<py::object>(kv.second);
      if (fk == "sel" || fk == "selector") {
        fs.selector_str = fv.cast<std::string>();
        has_sel = true;
      } else if (fk == "type") {
        fs.type = py_parse_value_type(fv);
        has_type = true;
      } else if (fk == "attr") {
        if (!fv.is_none()) {
          fs.attrs = py_str_or_list(fv);
          has_attr = true;
        }
      } else if (fk == "squish") {
        fs.squish = fv.cast<bool>();
      } else if (fk == "trim") {
        fs.trim = fv.cast<bool>();
      } else if (fk == "first") {
        fs.first_only = fv.cast<bool>();
      } else if (fk == "cast" || fk == "as" || fk == "to") {
        fs.cast = scraper::parse_value_type_name(fv.cast<std::string>());
        fs.cast_explicit = true;
      } else if (fk == "default") {
        fs.default_val = xsel::python::python_to_json(fv);
      } else if (fk == "join") {
        if (!fv.is_none()) {
          fs.join_delim = fv.cast<std::string>();
        }
      } else {
        throw std::runtime_error("extract_fields: unknown field option '" + fk +
                                 "' for '" + fs.key + "'");
      }
    }
    scraper::finalize_field_spec(fs, has_sel, has_type, has_attr);
    specs.push_back(std::move(fs));
  }
  scraper::InsertOptions opts;
  opts.allow_empty = allow_empty;
  return self.ExtractFields(std::move(specs), opts);
}

ScraperPy &py_apply_js_blocks(ScraperPy &self, const py::object &prefixes,
                              const py::object &aliases, bool strict = false) {
  std::vector<std::pair<std::string, std::string>> entries;
  if (py::isinstance<py::dict>(prefixes)) {
    for (const auto &item : prefixes.cast<py::dict>()) {
      entries.emplace_back(item.first.cast<std::string>(),
                           item.second.cast<std::string>());
    }
  } else {
    for (const auto &p : py_str_or_list(prefixes)) {
      if (p.size() > 1 && p.back() == '*') {
        std::string prefix = p.substr(0, p.size() - 1);
        std::string key = prefix;
        if (key.size() > 1 && key.back() == '_') {
          key.pop_back();
        }
        entries.emplace_back(std::move(prefix), std::move(key));
      } else {
        entries.emplace_back(p, p);
      }
    }
  }
  if (!aliases.is_none()) {
    for (const auto &item : aliases.cast<py::dict>()) {
      entries.emplace_back(item.first.cast<std::string>(),
                           item.second.cast<std::string>());
    }
  }
  return self.JsBlocksAliased(std::move(entries), strict);
}

} // namespace

#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
static jsoncons::json py_opt_json(const py::object &obj) {
  if (obj.is_none()) {
    return jsoncons::json::null();
  }
  if (py::isinstance<py::str>(obj)) {
    return jsoncons::json::parse(obj.cast<std::string>());
  }
  return python_to_json(obj);
}

static scraper::EidosContextSpec py_to_eidos_context(const py::object &ctx_obj,
                                                      bool merge) {
  scraper::EidosContextSpec spec;
  spec.merge = merge;
  if (ctx_obj.is_none()) {
    return spec;
  }
  if (py::isinstance<py::dict>(ctx_obj)) {
    spec.inline_overrides = python_to_json(ctx_obj);
  } else if (py::isinstance<py::str>(ctx_obj)) {
    const std::string s = ctx_obj.cast<std::string>();
    auto it = std::find_if_not(s.begin(), s.end(), [](unsigned char c) {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    });
    if (it != s.end() && *it == '{') {
      spec.inline_overrides = jsoncons::json::parse(s);
    } else if (!s.empty()) {
      if (merge) {
        spec.overlay_files.push_back(s);
      } else {
        spec.replace_file = s;
      }
    }
  } else {
    throw std::runtime_error("context must be a dict, JSON string, or file path");
  }
  return spec;
}

static scraper::EidosDiagSpec py_to_eidos_diag(bool strict,
                                                const std::string &diag_key,
                                                const py::object &diag_obj) {
  scraper::EidosDiagSpec spec;
  spec.strict = strict;
  spec.diag_key = diag_key;
  if (!diag_obj.is_none()) {
    spec.enabled = true;
    const jsoncons::json j = py_opt_json(diag_obj);
    if (!j.is_object()) {
      throw std::runtime_error("diag must be a dict or JSON object");
    }
    if (j.contains("min_fill_rate")) {
      spec.min_required_fill_rate = j["min_fill_rate"].as<float>();
    }
    if (j.contains("min_type_conformance")) {
      spec.min_type_conformance = j["min_type_conformance"].as<float>();
    }
    if (j.contains("max_simhash_hamming")) {
      spec.max_simhash_hamming = j["max_simhash_hamming"].as<uint8_t>();
    }
    if (j.contains("min_records")) {
      spec.min_record_count = j["min_records"].as<uint32_t>();
    }
    if (j.contains("max_cardinality_drop")) {
      spec.max_cardinality_drop_ratio = j["max_cardinality_drop"].as<float>();
    }
  }
  return spec;
}

static scraper::EidosCssSpec py_to_eidos_css(const py::object &css_obj) {
  scraper::EidosCssSpec spec;
  if (!css_obj.is_none()) {
    const jsoncons::json j = py_opt_json(css_obj);
    if (!j.is_object()) {
      throw std::runtime_error("css must be a dict or JSON object");
    }
    if (j.contains("canonicalize")) {
      spec.canonicalize = j["canonicalize"].as<bool>();
    }
    if (j.contains("files") && j["files"].is_array()) {
      for (const auto &f : j["files"].array_range()) {
        spec.css_files.push_back(f.as_string());
      }
    }
    if (j.contains("inline") && j["inline"].is_array()) {
      for (const auto &c : j["inline"].array_range()) {
        spec.css_inline.push_back(c.as_string());
      }
    }
    if (j.contains("store")) {
      spec.css_store_file = j["store"].as_string();
    }
    if (j.contains("min_jaccard")) {
      spec.min_prop_jaccard = j["min_jaccard"].as<float>();
    }
    if (j.contains("max_hamming")) {
      spec.max_simhash_hamming = j["max_hamming"].as<uint8_t>();
    }
    if (j.contains("include_inline")) {
      spec.include_inline_styles = j["include_inline"].as<bool>();
    }
    if (j.contains("resolve_links")) {
      spec.resolve_local_links = j["resolve_links"].as<bool>();
    }
    if (j.contains("base_dir")) {
      spec.base_dir = j["base_dir"].as_string();
    }
    if (j.contains("detect_minified")) {
      spec.detect_minified = j["detect_minified"].as<bool>();
    }
  }
  return spec;
}

static scraper::EidosAblationSpec
py_to_eidos_ablation(const py::object &abl_obj) {
  scraper::EidosAblationSpec spec;
  if (!abl_obj.is_none()) {
    const jsoncons::json j = py_opt_json(abl_obj);
    if (!j.is_object()) {
      throw std::runtime_error("ablation must be a dict or JSON object");
    }
    if (j.contains("wrapper_contraction")) {
      spec.enable_wrapper_contraction = j["wrapper_contraction"].as<bool>();
    }
    if (j.contains("dbscan")) {
      spec.enable_dbscan_clustering = j["dbscan"].as<bool>();
    }
    if (j.contains("token_lcs")) {
      spec.enable_token_lcs = j["token_lcs"].as<bool>();
    }
    if (j.contains("pta")) {
      spec.enable_partial_tree_alignment = j["pta"].as<bool>();
    }
    if (j.contains("minhash_lsh")) {
      spec.enable_minhash_lsh = j["minhash_lsh"].as<bool>();
    }
    if (j.contains("weighted_stm")) {
      spec.enable_weighted_stm = j["weighted_stm"].as<bool>();
    }
    if (j.contains("landmark_anchoring")) {
      spec.enable_landmark_anchoring = j["landmark_anchoring"].as<bool>();
    }
    if (j.contains("context_propagation")) {
      spec.enable_context_propagation = j["context_propagation"].as<bool>();
    }
    if (j.contains("apted")) {
      spec.enable_apted_alignment = j["apted"].as<bool>();
    }
    if (j.contains("apted_max_nodes")) {
      spec.apted_max_nodes = j["apted_max_nodes"].as<uint32_t>();
    }
    if (j.contains("disjunctive_schemas")) {
      spec.enable_disjunctive_schemas = j["disjunctive_schemas"].as<bool>();
    }
    if (j.contains("unordered_siblings")) {
      spec.enable_unordered_sibling_alignment =
          j["unordered_siblings"].as<bool>();
    }
    if (j.contains("robust_locators")) {
      spec.enable_robust_locators = j["robust_locators"].as<bool>();
    }
    if (j.contains("bipartite_slots")) {
      spec.enable_bipartite_slot_matching = j["bipartite_slots"].as<bool>();
    }
    if (j.contains("sais")) {
      spec.enable_sais_suffix_array = j["sais"].as<bool>();
    }
    if (j.contains("hdbscan")) {
      spec.enable_hdbscan_clustering = j["hdbscan"].as<bool>();
    }
    if (j.contains("multipage_exalg_trinity")) {
      spec.enable_multipage_exalg_trinity =
          j["multipage_exalg_trinity"].as<bool>();
    }
    if (j.contains("cetd")) {
      spec.enable_cetd_boilerplate_removal = j["cetd"].as<bool>();
    }
  }
  return spec;
}
#endif

void register_scraper_bindings(py::module_ &m) {
  py::class_<DocumentPy, std::shared_ptr<DocumentPy>>(m, "Document")
      .def_static("from_string", &DocumentPy::from_string, py::arg("content"))
      .def_static("from_file", &DocumentPy::from_file, py::arg("filename"));

  py::enum_<scraper::ErrorPolicy>(m, "ErrorPolicy")
      .value("LogAndContinue", scraper::ErrorPolicy::LogAndContinue)
      .value("ThrowOnError", scraper::ErrorPolicy::ThrowOnError)
      .value("CollectErrors", scraper::ErrorPolicy::CollectErrors);

  py::class_<PyBlockContext>(m, "_BlockContext")
      .def("__enter__", &PyBlockContext::enter,
           py::return_value_policy::reference_internal)
      .def("__exit__", &PyBlockContext::exit, py::arg("exc_type"),
           py::arg("exc_val"), py::arg("exc_tb"));

  py::class_<ScraperPy, std::shared_ptr<ScraperPy>>(m, "ScraperPy")
      .def(py::init<>())
      .def("from_string", &ScraperPy::from_string_py, py::arg("content"))
      .def("from_file", &ScraperPy::from_file_py, py::arg("filename"))
      .def("from_document", &ScraperPy::from_document_py, py::arg("document"))
      .def("set_error_policy",
           [](ScraperPy &self, scraper::ErrorPolicy policy) {
             self.set_error_policy(policy);
           },
           py::arg("policy"))
      .def("error_policy",
           [](const ScraperPy &self) { return self.error_policy(); })
      .def("errors", [](const ScraperPy &self) { return self.errors(); })
      .def("clear_errors", [](ScraperPy &self) { self.clear_errors(); })
      .def("metrics",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(self.metrics().to_json());
           })
      .def("reset_metrics", [](ScraperPy &self) { self.reset_metrics(); })
      .def("set_strict_js",
           [](ScraperPy &self, bool strict) { self.set_strict_js(strict); },
           py::arg("strict") = true)
      .def_property(
          "strict_js", [](const ScraperPy &self) { return self.strict_js(); },
          [](ScraperPy &self, bool strict) { self.set_strict_js(strict); })
      .def("set_max_scan_bytes",
           [](ScraperPy &self, size_t max_bytes) {
             self.set_max_scan_bytes(max_bytes);
           },
           py::arg("max_bytes"))
      .def_property(
          "max_scan_bytes",
          [](const ScraperPy &self) { return self.max_scan_bytes(); },
          [](ScraperPy &self, size_t max_bytes) {
            self.set_max_scan_bytes(max_bytes);
          })
      .def("set_max_digger_tokens",
           [](ScraperPy &self, size_t max_tokens) {
             self.set_max_digger_tokens(max_tokens);
           },
           py::arg("max_tokens"))
      .def_property(
          "max_digger_tokens",
          [](const ScraperPy &self) { return self.max_digger_tokens(); },
          [](ScraperPy &self, size_t max_tokens) {
            self.set_max_digger_tokens(max_tokens);
          })
      .def("set_js_timeout_ms",
           [](ScraperPy &self, size_t ms) { self.set_js_timeout_ms(ms); },
           py::arg("ms"))
      .def("set_js_memory_limit",
           [](ScraperPy &self, size_t bytes) {
             self.set_js_memory_limit(bytes);
           },
           py::arg("bytes"))
      .def("set_js_url",
           [](ScraperPy &self, std::string url) {
             self.set_js_url(std::move(url));
           },
           py::arg("url"))
      .def("set_js_browser_shims",
           [](ScraperPy &self, bool enabled) {
             self.set_js_browser_shims(enabled);
           },
           py::arg("enabled") = true)
      .def("set_js_shim_config",
           [](ScraperPy &self, const py::dict &config) {
             self.set_js_shim_config(
                 scraper::js::json_to_shim_config(xsel::python::python_to_json(config)));
           },
           py::arg("config"))
      .def(
          "set_js_debug",
          [](ScraperPy &self, bool enabled, bool trace_calls,
             bool trace_dom_mutations, bool trace_missing_access,
             std::string_view missing_access_mode, bool capture_console,
             bool echo_console_stderr, size_t max_trace_entries,
             bool detect_mocks) {
            scraper::js::JsDebugConfig cfg;
            if (detect_mocks && enabled) {
              cfg = scraper::js::JsDebugConfig::detect_mocks(echo_console_stderr);
              cfg.max_trace_entries = max_trace_entries;
            } else {
              cfg.enabled = enabled;
              cfg.trace_calls = enabled && trace_calls;
              cfg.trace_dom_mutations = enabled && trace_dom_mutations;
              cfg.trace_missing_access = enabled && trace_missing_access;
              cfg.capture_console = enabled && capture_console;
              cfg.echo_console_stderr = echo_console_stderr;
              cfg.max_trace_entries = max_trace_entries;
              if (missing_access_mode == "stub") {
                cfg.missing_access_mode =
                    scraper::js::MissingAccessMode::AutoStub;
              } else if (missing_access_mode == "strict") {
                cfg.missing_access_mode =
                    scraper::js::MissingAccessMode::StrictThrow;
              } else if (missing_access_mode == "log") {
                cfg.missing_access_mode =
                    scraper::js::MissingAccessMode::LogOnly;
              } else {
                throw std::invalid_argument(
                    std::string("Unknown missing_access_mode: ") +
                    std::string(missing_access_mode) +
                    " (expected 'log', 'stub', or 'strict')");
              }
            }
            self.set_js_debug(cfg);
          },
          py::arg("enabled") = true, py::arg("trace_calls") = true,
          py::arg("trace_dom_mutations") = true,
          py::arg("trace_missing_access") = true,
          py::arg("missing_access_mode") = "log",
          py::arg("capture_console") = true,
          py::arg("echo_console_stderr") = false,
          py::arg("max_trace_entries") = 4096,
          py::arg("detect_mocks") = false)
      .def(
          "js_mock_value",
          [](ScraperPy &self, std::string_view path, const py::object &val) {
            self.js_mock_value(path, xsel::python::python_to_json(val));
          },
          py::arg("path"), py::arg("value"))
      .def(
          "js_mock_fn",
          [](ScraperPy &self, std::string_view path, std::string_view code) {
            self.js_mock_fn(path, code);
          },
          py::arg("path"), py::arg("code"))
      .def(
          "js_mock_fetch",
          [](ScraperPy &self, std::string_view pattern, int status,
             std::string_view body, const py::object &headers) {
            jsoncons::json hdrs = headers.is_none()
                                      ? jsoncons::json::object()
                                      : xsel::python::python_to_json(headers);
            self.js_mock_fetch(pattern, status, body, hdrs);
          },
          py::arg("pattern"), py::arg("status") = 200, py::arg("body") = "",
          py::arg("headers") = py::none())
      .def(
          "add_js_spy",
          [](ScraperPy &self, std::string_view path) { self.add_js_spy(path); },
          py::arg("path"))
      .def(
          "js_spy",
          [](ScraperPy &self, std::string_view path) -> ScraperPy & {
            return self.JsSpy(path);
          },
          py::arg("path"), py::return_value_policy::reference_internal)
      .def("js_debug_report",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(
                 self.js_debug_report().to_json());
           })
      .def("js_needed_mocks",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(
                 self.js_debug_report().to_json()["needed_mocks"]);
           })
      .def("js_shim_state",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(
                 self.js_shim_state().to_json());
           })
      .def(
          "js_mock",
          [](ScraperPy &self, std::string_view path,
             const py::object &val) -> ScraperPy & {
            return self.JsMockValue(path, xsel::python::python_to_json(val));
          },
          py::arg("path"), py::arg("value"),
          py::return_value_policy::reference_internal)
      .def("js_debug",
           [](ScraperPy &self, std::string_view key) -> ScraperPy & {
             return self.JsDebug(key);
           },
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("js_shim_state",
           [](ScraperPy &self, std::string_view key) -> ScraperPy & {
             return self.JsShimState(key);
           },
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("exec_scripts", &ScraperPy::ExecScripts,
           py::arg("selector") = "script", py::arg("ignore_errors") = false,
           py::return_value_policy::reference_internal)
      .def("eval_js",
           [](ScraperPy &self, std::string_view code, std::string_view key)
               -> ScraperPy & { return self.EvalJs(code, key); },
           py::arg("code"), py::arg("key") = "",
           py::return_value_policy::reference_internal)
      .def("select", &ScraperPy::Select, py::arg("selector"),
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("text", &ScraperPy::Text, py::arg("own_text") = false,
           py::return_value_policy::reference_internal)
      .def(
          "attr",
          [](ScraperPy &self, const py::object &attr_name) -> ScraperPy & {
            if (py::isinstance<py::str>(attr_name)) {
              return self.Attr(attr_name.cast<std::string>());
            }
            return self.AttrFallback(py_str_or_list(attr_name));
          },
          py::arg("attr_name"), py::return_value_policy::reference_internal)
      .def("find_all", &py_apply_find<true>, py::arg("sel"),
           py::arg("type") = py::none(), py::arg("attr") = py::str(""),
           py::arg("squish") = false, py::arg("required") = false,
           py::return_value_policy::reference_internal)
      .def("find", &py_apply_find<false>, py::arg("sel"),
           py::arg("type") = py::none(), py::arg("attr") = py::str(""),
           py::arg("squish") = true, py::arg("required") = false,
           py::return_value_policy::reference_internal)
      .def("extract_fields", &py_apply_extract_fields, py::arg("spec"),
           py::arg("allow_empty") = false,
           py::return_value_policy::reference_internal)
      .def("fields", &py_apply_extract_fields, py::arg("spec"),
           py::arg("allow_empty") = false,
           py::return_value_policy::reference_internal)
      .def("trim", &ScraperPy::Trim,
           py::return_value_policy::reference_internal)
      .def("squish", &ScraperPy::Squish,
           py::return_value_policy::reference_internal)
      .def("normalize_whitespace", &ScraperPy::Squish,
           py::return_value_policy::reference_internal)
      .def("lower", &ScraperPy::Lower,
           py::return_value_policy::reference_internal)
      .def("upper", &ScraperPy::Upper,
           py::return_value_policy::reference_internal)
      .def("unescape", &ScraperPy::Unescape, py::arg("url_decode") = true,
           py::return_value_policy::reference_internal)
      .def(
          "replace",
          [](ScraperPy &self, const py::object &from_or_mapping,
             const std::string &to_str, bool first_only) -> ScraperPy & {
            if (py::isinstance<py::dict>(from_or_mapping)) {
              py::dict d = from_or_mapping.cast<py::dict>();
              absl::flat_hash_map<std::string, std::string> map;
              map.reserve(d.size());
              for (const auto &kv : d) {
                map.emplace(kv.first.cast<std::string>(),
                            kv.second.cast<std::string>());
              }
              return self.Replace(map);
            }
            return self.Replace(from_or_mapping.cast<std::string>(), to_str,
                                first_only);
          },
          py::arg("from_str"), py::arg("to_str") = "",
          py::arg("first_only") = false,
          py::return_value_policy::reference_internal)
      .def("split", &ScraperPy::Split, py::arg("delimiter"),
           py::arg("keep_empty_parts") = false,
           py::return_value_policy::reference_internal)
      .def("join", &ScraperPy::Join, py::arg("delimiter"),
           py::return_value_policy::reference_internal)
      .def("prepend", &ScraperPy::Prepend, py::arg("prefix_str"),
           py::return_value_policy::reference_internal)
      .def("append", &ScraperPy::Append, py::arg("suffix_str"),
           py::return_value_policy::reference_internal)
      .def("drop_empty", &ScraperPy::DropEmpty, py::arg("also_trim") = true,
           py::return_value_policy::reference_internal)
      .def("substring", &ScraperPy::Substring, py::arg("start_pos"),
           py::arg("length") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("strip_comments", &ScraperPy::StripComments,
           py::arg("multiline") = true, py::arg("single_line") = true,
           py::return_value_policy::reference_internal)
      .def("regex_replace", &ScraperPy::RegexReplace, py::arg("pattern"),
           py::arg("replacement"), py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_filter", &ScraperPy::RegexFilter, py::arg("pattern"),
           py::arg("negate") = false, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_extract", &ScraperPy::RegexExtract, py::arg("pattern"),
           py::arg("group_index") = 0, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_find_all", &ScraperPy::RegexFindAll, py::arg("pattern"),
           py::arg("group_index") = 0, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_groups", &ScraperPy::RegexGroups, py::arg("pattern"),
           py::arg("flags") = std::nullopt, py::arg("prefix") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("filter", &ScraperPy::Filter, py::arg("patterns"),
           py::return_value_policy::reference_internal)
      .def("filter_all", &ScraperPy::FilterAll, py::arg("patterns"),
           py::return_value_policy::reference_internal)
      .def("regex_split", &ScraperPy::RegexSplit, py::arg("pattern"),
           py::arg("keep_empty") = false, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_count", &ScraperPy::RegexCount, py::arg("pattern"),
           py::arg("flags") = std::nullopt, py::arg("key") = "",
           py::return_value_policy::reference_internal)
      .def(
          "set",
          [](ScraperPy &self, const std::string &name,
             scraper::InsertOptions opts,
             const std::string &type) -> ScraperPy & {
            return self.Set(name, opts, scraper::parse_value_type_name(type));
          },
          py::arg("name"), py::arg("opts") = scraper::InsertOptions{},
          py::arg("type") = "string",
          py::return_value_policy::reference_internal)
      .def("append_to", &ScraperPy::AppendTo, py::arg("key"),
           py::arg("allow_empty") = false,
           py::return_value_policy::reference_internal)
      .def("count", &ScraperPy::Count, py::arg("dict_key"),
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("first", &ScraperPy::First, py::arg("count") = 1,
           py::return_value_policy::reference_internal)
      .def("last", &ScraperPy::Last, py::arg("count") = 1,
           py::return_value_policy::reference_internal)
      .def("nth", &ScraperPy::Nth, py::arg("index"),
           py::return_value_policy::reference_internal)
      .def("slice", &ScraperPy::Slice, py::arg("start_index"),
           py::arg("end_index_inclusive"),
           py::return_value_policy::reference_internal)
      .def("unique", &ScraperPy::Unique, py::arg("preserve_order") = true,
           py::return_value_policy::reference_internal)
      .def("default", &ScraperPy::Default, py::arg("default_value"),
           py::return_value_policy::reference_internal)
      .def("js_block", &ScraperPy::JsBlock, py::arg("prefix") = "",
           py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("extract_js_block", &ScraperPy::JsBlock, py::arg("prefix") = "",
           py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("js_blocks", &py_apply_js_blocks, py::arg("prefixes"),
           py::arg("aliases") = py::none(), py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("extract_js_blocks", &py_apply_js_blocks, py::arg("prefixes"),
           py::arg("aliases") = py::none(), py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("parse_js", &ScraperPy::ParseJs, py::arg("objname"),
           py::arg("simplify") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("flatten", &ScraperPy::Flatten,
           py::return_value_policy::reference_internal)
      .def("rename_keys",
           [](ScraperPy &self, const py::object &pairs) -> ScraperPy & {
             absl::flat_hash_map<std::string, std::string> rename_map;
             if (py::isinstance<py::dict>(pairs)) {
               py::dict d = pairs.cast<py::dict>();
               rename_map.reserve(d.size());
               for (const auto &kv : d) {
                 rename_map.emplace(kv.first.cast<std::string>(),
                                    kv.second.cast<std::string>());
               }
             } else {
               const auto list = py_str_or_list(pairs);
               if (list.size() % 2 != 0) {
                 throw std::runtime_error(
                     "rename_keys() requires a dict {old: new} or even-length "
                     "list [old, new, ...]");
               }
               rename_map.reserve(list.size() / 2);
               for (size_t i = 0; i < list.size(); i += 2) {
                 rename_map.emplace(list[i], list[i + 1]);
               }
             }
             return self.RenameKeys(std::move(rename_map));
           },
           py::arg("pairs"), py::return_value_policy::reference_internal)
      .def("merge_keys",
           [](ScraperPy &self, const py::object &source_keys,
              const std::string &target_key) -> ScraperPy & {
             return self.MergeKeys(py_str_or_list(source_keys), target_key);
           },
           py::arg("source_keys"), py::arg("target_key"),
           py::return_value_policy::reference_internal)
      .def("pick_keys", &ScraperPy::PickKeys, py::arg("keys_to_keep"),
           py::return_value_policy::reference_internal)
      .def("omit_keys", &ScraperPy::OmitKeys, py::arg("keys_to_remove"),
           py::return_value_policy::reference_internal)
      .def(
          "debug",
          [](ScraperPy &self, const std::string &prefix, bool print_dict,
             bool print_node) -> ScraperPy & {
            return self.Debug(prefix, print_dict, print_node);
          },
          py::arg("prefix") = "DEBUG: ", py::arg("print_dict") = false,
          py::arg("print_node") = false,
          py::return_value_policy::reference_internal)
      .def("sort_array", &ScraperPy::SortArray, py::arg("ascending") = true,
           py::return_value_policy::reference_internal)
      .def("deduplicate", &ScraperPy::Deduplicate,
           py::return_value_policy::reference_internal)
      .def("jmespath", &ScraperPy::JmesPath, py::arg("expr"),
           py::return_value_policy::reference_internal)
      .def("jsonpath", &ScraperPy::JsonPath, py::arg("expr"),
           py::return_value_policy::reference_internal)
      .def(
          "json_parse",
          [](ScraperPy &self, const std::string &objname, bool allow_comments,
             bool allow_trailing_comma, bool allow_inf_and_nan,
             bool lossless_number, int max_nesting_depth, bool strict,
             bool lenient) -> ScraperPy & {
            return self.JsonParse(
                objname,
                make_json_parse_options(allow_comments, allow_trailing_comma,
                                        allow_inf_and_nan, lossless_number,
                                        max_nesting_depth),
                strict, scraper::InsertOptions{}, lenient);
          },
          py::arg("objname") = "", py::arg("allow_comments") = false,
          py::arg("allow_trailing_comma") = false,
          py::arg("allow_inf_and_nan") = false,
          py::arg("lossless_number") = false,
          py::arg("max_nesting_depth") = 1024, py::arg("strict") = true,
          py::arg("lenient") = false,
          py::return_value_policy::reference_internal)
      .def("json_dump", &ScraperPy::JsonDump, py::arg("pretty") = false,
           py::arg("indent") = 2, py::arg("source_key") = "",
           py::return_value_policy::reference_internal)
      .def(
          "csv_parse",
          [](ScraperPy &self, const std::string &objname, bool assume_header,
             const std::string &delimiter, bool trim,
             bool strict) -> ScraperPy & {
            return self.CsvParse(
                objname, make_csv_options(assume_header, delimiter, trim),
                strict);
          },
          py::arg("objname") = "", py::arg("assume_header") = true,
          py::arg("delimiter") = ",", py::arg("trim") = true,
          py::arg("strict") = true, py::return_value_policy::reference_internal)
      .def(
          "csv_dump",
          [](ScraperPy &self, bool assume_header, const std::string &delimiter,
             bool trim, const std::string &source_key) -> ScraperPy & {
            return self.CsvDump(
                make_csv_options(assume_header, delimiter, trim), source_key);
          },
          py::arg("assume_header") = true, py::arg("delimiter") = ",",
          py::arg("trim") = true, py::arg("source_key") = "",
          py::return_value_policy::reference_internal)
      .def(
          "json_schema",
          [](ScraperPy &self, py::object schema, bool strict,
             const std::string &error_key) -> ScraperPy & {
            return self.JsonSchema(xsel::python::python_to_json(schema), strict,
                                   error_key);
          },
          py::arg("schema"), py::arg("strict") = true,
          py::arg("error_key") = "_schema_errors",
          py::return_value_policy::reference_internal)
      .def("parse_number", &ScraperPy::ParseNumber, py::arg("decimal") = ".",
           py::arg("thousands") = ",", py::arg("allow_float") = true,
           py::arg("key") = "", py::arg("opts") = scraper::InsertOptions{},
           py::arg("compact") = false, py::arg("si") = false,
           py::arg("si_loose") = false,
           py::return_value_policy::reference_internal)
      .def("parse_duration", &ScraperPy::ParseDuration, py::arg("key") = "",
           py::arg("unit") = "seconds",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def(
          "to_int",
          [](ScraperPy &self, const std::string &key,
             const py::object &default_val) -> ScraperPy & {
            return self.ToInt(key, py_optional_json(default_val));
          },
          py::arg("key") = "", py::arg("default_val") = py::none(),
          py::return_value_policy::reference_internal)
      .def(
          "to_float",
          [](ScraperPy &self, const std::string &key,
             const py::object &default_val) -> ScraperPy & {
            return self.ToFloat(key, py_optional_json(default_val));
          },
          py::arg("key") = "", py::arg("default_val") = py::none(),
          py::return_value_policy::reference_internal)
      .def(
          "to_bool",
          [](ScraperPy &self, const std::string &key,
             const py::object &default_val) -> ScraperPy & {
            return self.ToBool(key, py_optional_json(default_val));
          },
          py::arg("key") = "", py::arg("default_val") = py::none(),
          py::return_value_policy::reference_internal)
      .def(
          "cast_keys",
          [](ScraperPy &self, const py::dict &schema) -> ScraperPy & {
            absl::flat_hash_map<std::string, scraper::ValueType> typed;
            typed.reserve(schema.size());
            for (const auto &item : schema) {
              typed.emplace(item.first.cast<std::string>(),
                            scraper::parse_value_type_name(
                                item.second.cast<std::string>()));
            }
            return self.CastKeys(std::move(typed));
          },
          py::arg("schema"), py::return_value_policy::reference_internal)
      .def("resolve_url", &ScraperPy::ResolveUrl, py::arg("base_url"),
           py::return_value_policy::reference_internal)
      .def("url_part", &ScraperPy::UrlPart, py::arg("part"),
           py::return_value_policy::reference_internal)
      .def("query_param", &ScraperPy::QueryParam, py::arg("name"),
           py::arg("default_val") = "",
           py::return_value_policy::reference_internal)
      .def("strip_query", &ScraperPy::StripQuery,
           py::arg("keep_params") = std::vector<std::string>{},
           py::arg("drop_params") = std::vector<std::string>{},
           py::return_value_policy::reference_internal)
      .def("filter_urls", &ScraperPy::FilterUrls,
           py::arg("allowed_domains") = std::vector<std::string>{},
           py::arg("blocked_domains") = std::vector<std::string>{},
           py::arg("allowed_schemes") =
               std::vector<std::string>{"http", "https"},
           py::arg("same_origin_of") = "",
           py::return_value_policy::reference_internal)
      .def("slugify", &ScraperPy::Slugify, py::arg("separator") = "-",
           py::arg("max_len") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("url_decode", &ScraperPy::UrlDecode,
           py::arg("plus_as_space") = false,
           py::return_value_policy::reference_internal)
      .def("url_encode", &ScraperPy::UrlEncode,
           py::arg("space_as_plus") = false,
           py::return_value_policy::reference_internal)
      .def("set_query_param", &ScraperPy::SetQueryParam, py::arg("name"),
           py::arg("value"), py::return_value_policy::reference_internal)
      .def(
          "merge_query_params",
          [](ScraperPy &self,
             const std::map<std::string, std::string> &params) -> ScraperPy & {
            std::vector<std::pair<std::string, std::string>> vec(params.begin(),
                                                                 params.end());
            return self.MergeQueryParams(std::move(vec));
          },
          py::arg("params"), py::return_value_policy::reference_internal)
      .def("normalize_url", &ScraperPy::NormalizeUrl,
           py::arg("sort_query") = true, py::arg("strip_fragment") = true,
           py::arg("strip_default_port") = true,
           py::return_value_policy::reference_internal)
      .def("html", &ScraperPy::Html, py::arg("outer") = false,
           py::return_value_policy::reference_internal)
      .def(
          "outer_html",
          [](ScraperPy &self) -> ScraperPy & { return self.Html(true); },
          py::return_value_policy::reference_internal)
      .def("tag_name", &ScraperPy::TagName,
           py::return_value_policy::reference_internal)
      .def("classes", &ScraperPy::Classes,
           py::return_value_policy::reference_internal)
      .def("attrs", &ScraperPy::Attrs, py::arg("data_only") = false,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("strip_tags", &ScraperPy::StripTags,
           py::return_value_policy::reference_internal)
      .def("base64_encode", &ScraperPy::Base64Encode,
           py::arg("urlsafe") = false,
           py::return_value_policy::reference_internal)
      .def("base64_decode", &ScraperPy::Base64Decode,
           py::arg("urlsafe") = false,
           py::return_value_policy::reference_internal)
      .def("hash", &ScraperPy::Hash, py::arg("algo") = "fnv1a64",
           py::return_value_policy::reference_internal)
      .def("truncate", &ScraperPy::Truncate, py::arg("max_len"),
           py::arg("suffix") = "...",
           py::return_value_policy::reference_internal)
      .def("strip_control_chars", &ScraperPy::StripControlChars,
           py::arg("keep_newlines") = true,
           py::return_value_policy::reference_internal)
      .def("hex_encode", &ScraperPy::HexEncode,
           py::return_value_policy::reference_internal)
      .def("hex_decode", &ScraperPy::HexDecode,
           py::arg("allow_0x_prefix") = true,
           py::return_value_policy::reference_internal)
      .def("hmac_sha256", &ScraperPy::HmacSha256, py::arg("secret"),
           py::return_value_policy::reference_internal)
      .def("extract_many", &ScraperPy::ExtractMany, py::arg("patterns"),
           py::arg("unique") = true,
           py::return_value_policy::reference_internal)
      .def("sort", &ScraperPy::Sort, py::arg("ascending") = true,
           py::arg("numeric") = false,
           py::return_value_policy::reference_internal)
      .def("reverse", &ScraperPy::Reverse,
           py::return_value_policy::reference_internal)
      .def("zip_keys", &ScraperPy::ZipKeys, py::arg("keys_key"),
           py::arg("values_key"), py::arg("target_key") = "",
           py::return_value_policy::reference_internal)
      .def("xpath", &ScraperPy::XPath, py::arg("expr"), py::arg("attr") = "",
           py::return_value_policy::reference_internal)
#ifdef XSEL_USE_XPATH3
      .def("xpath3", &ScraperPy::XPath3, py::arg("expr"), py::arg("attr") = "",
           py::return_value_policy::reference_internal)
#endif
      .def("table", &ScraperPy::Table, py::arg("key") = "",
           py::arg("header") = true, py::arg("normalize_headers") = false,
           py::arg("trim_cells") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("dl", &ScraperPy::Dl, py::arg("key") = "",
           py::arg("normalize_keys") = false, py::arg("trim_values") = true,
           py::arg("collapse_single") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("lists", &ScraperPy::Lists, py::arg("key") = "",
           py::arg("nested") = true, py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("headings", &ScraperPy::Headings, py::arg("key") = "",
           py::arg("min_level") = 1, py::arg("max_level") = 6,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def(
          "closest",
          [](ScraperPy &self, const std::string &selector,
             const std::string &attr, bool own_text, bool html,
             bool include_self) -> ScraperPy & {
            return self.Closest(selector, attr, own_text, html, include_self);
          },
          py::arg("selector"), py::arg("attr") = "",
          py::arg("own_text") = false, py::arg("html") = false,
          py::arg("include_self") = true,
          py::return_value_policy::reference_internal)
      .def(
          "parent",
          [](ScraperPy &self, const std::string &attr, bool own_text,
             bool html) -> ScraperPy & {
            return self.Parent(attr, own_text, html);
          },
          py::arg("attr") = "", py::arg("own_text") = false,
          py::arg("html") = false, py::return_value_policy::reference_internal)
      .def(
          "siblings",
          [](ScraperPy &self, const std::string &selector,
             const std::string &direction, const std::string &attr,
             bool own_text, bool html) -> ScraperPy & {
            return self.Siblings(selector, direction, attr, own_text, html);
          },
          py::arg("selector") = "", py::arg("direction") = "all",
          py::arg("attr") = "", py::arg("own_text") = false,
          py::arg("html") = false, py::return_value_policy::reference_internal)
      .def("forms", &ScraperPy::Forms, py::arg("key") = "",
           py::arg("include_hidden") = true, py::arg("include_options") = true,
           py::arg("base_url") = "", py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("microdata", &ScraperPy::Microdata, py::arg("key") = "",
           py::arg("resolve_urls") = false, py::arg("base_url") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "raw",
           py::return_value_policy::reference_internal)
      .def("extract_links", &ScraperPy::ExtractLinks, py::arg("key") = "",
           py::arg("base_url") = "", py::arg("unique") = true,
           py::arg("include_rel_links") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "raw",
           py::return_value_policy::reference_internal)
      .def("extract_media", &ScraperPy::ExtractMedia, py::arg("key") = "",
           py::arg("base_url") = "", py::arg("parse_srcset") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("readability", &ScraperPy::Readability, py::arg("key") = "",
           py::arg("include_html") = false, py::arg("include_headings") = true,
           py::arg("min_text_len") = 25,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("set_strict_eidos",
           [](ScraperPy &self, bool strict) -> ScraperPy & {
             self.set_strict_eidos(strict);
             return self;
           },
           py::arg("strict") = true,
           py::return_value_policy::reference_internal)
#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
      .def("eidos_extract",
           [](ScraperPy &self, const py::object &model,
              const std::string &key, bool normalize,
              const std::string &base_url, bool include_regions,
              const py::object &bind, bool strict, const std::string &diag_key,
              const py::object &diag, const py::object &css,
              const std::string &model_path, bool bipartite_slots,
              const scraper::InsertOptions &opts) -> ScraperPy & {
             scraper::EidosExtractSpec spec;
             if (!model.is_none()) {
               spec.model = py::isinstance<py::dict>(model)
                                ? python_to_json(model).to_string()
                                : model.cast<std::string>();
             }
             spec.model_path = model_path;
             spec.key = key;
             spec.normalize = normalize;
             spec.base_url = base_url;
             spec.include_regions = include_regions;
             spec.bipartite_slots = bipartite_slots;
             spec.bind = py_opt_json(bind);
             spec.diag = py_to_eidos_diag(strict, diag_key, diag);
             spec.css = py_to_eidos_css(css);
             return self.EidosExtract(std::move(spec), opts);
           },
           py::arg("model") = py::none(), py::arg("key") = "",
           py::arg("normalize") = false, py::arg("base_url") = "",
           py::arg("include_regions") = false, py::arg("bind") = py::none(),
           py::arg("strict") = false, py::arg("diag_key") = "",
           py::arg("diag") = py::none(), py::arg("css") = py::none(),
           py::arg("model_path") = "", py::arg("bipartite_slots") = false,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("eidos_fit",
           [](ScraperPy &self, const std::string &key, const std::string &mode,
              uint32_t top_k, float similarity, uint8_t simhash_hamming,
              float min_entropy, bool ignore_hashed_classes,
              bool keep_all_attrs, bool iterative_full_page,
              bool dedup_mirror_attrs, const std::vector<std::string> &seeds,
              const py::object &labeled_seeds, const py::object &bind,
              bool normalize, const std::string &base_url,
              bool include_regions, const py::object &context,
              bool context_merge, bool strict, const std::string &diag_key,
              const py::object &diag, const py::object &css,
              const py::object &ablation, const std::string &save_model_key,
              const std::string &model_path,
              const std::string &model_meta_path, bool bipartite_slots,
              const scraper::InsertOptions &opts) -> ScraperPy & {
             scraper::EidosFitSpec spec;
             spec.key = key;
             spec.mode = mode;
             spec.top_k = top_k;
             spec.similarity = similarity;
             spec.simhash_hamming = simhash_hamming;
             spec.min_entropy = min_entropy;
             spec.ignore_hashed_classes = ignore_hashed_classes;
             spec.keep_all_attrs = keep_all_attrs;
             spec.iterative_full_page = iterative_full_page;
             spec.dedup_mirror_attrs = dedup_mirror_attrs;
             spec.wanted_seeds = seeds;
             if (!labeled_seeds.is_none()) {
               for (const auto &item : labeled_seeds.cast<py::dict>()) {
                 spec.labeled_seeds[item.first.cast<std::string>()] =
                     item.second.cast<std::vector<std::string>>();
               }
             }
             spec.bind = py_opt_json(bind);
             spec.normalize = normalize;
             spec.base_url = base_url;
             spec.include_regions = include_regions;
             spec.bipartite_slots = bipartite_slots;
             spec.context = py_to_eidos_context(context, context_merge);
             spec.diag = py_to_eidos_diag(strict, diag_key, diag);
             spec.css = py_to_eidos_css(css);
             spec.ablation = py_to_eidos_ablation(ablation);
             spec.save_model_key = save_model_key;
             spec.model_path = model_path;
             spec.model_meta_path = model_meta_path;
             return self.EidosFit(std::move(spec), opts);
           },
           py::arg("key") = "", py::arg("mode") = "auto",
           py::arg("top_k") = 1, py::arg("similarity") = 0.65f,
           py::arg("simhash_hamming") = 12, py::arg("min_entropy") = 0.05f,
           py::arg("ignore_hashed_classes") = true,
           py::arg("keep_all_attrs") = false,
           py::arg("iterative_full_page") = false,
           py::arg("dedup_mirror_attrs") = true,
           py::arg("seeds") = std::vector<std::string>{},
           py::arg("labeled_seeds") = py::none(), py::arg("bind") = py::none(),
           py::arg("normalize") = false, py::arg("base_url") = "",
           py::arg("include_regions") = false, py::arg("context") = py::none(),
           py::arg("context_merge") = true, py::arg("strict") = false,
           py::arg("diag_key") = "", py::arg("diag") = py::none(),
           py::arg("css") = py::none(), py::arg("ablation") = py::none(),
           py::arg("save_model_key") = "", py::arg("model_path") = "",
           py::arg("model_meta_path") = "", py::arg("bipartite_slots") = false,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("eidos_auto",
           [](ScraperPy &self, const std::string &model_id,
              const std::string &key, const std::string &mode, uint32_t top_k,
              float similarity, uint8_t simhash_hamming, float min_entropy,
              bool ignore_hashed_classes, bool keep_all_attrs,
              bool iterative_full_page, bool dedup_mirror_attrs,
              const std::vector<std::string> &seeds,
              const py::object &labeled_seeds, const py::object &bind,
              bool normalize, const std::string &base_url,
              bool include_regions, bool bipartite_slots, bool refit_on_drift,
              uint32_t max_refits, uint32_t warmup_docs,
              const py::object &context, bool context_merge, bool strict,
              const std::string &diag_key, const py::object &diag,
              const py::object &css, const py::object &ablation,
              const std::string &save_model_key, const std::string &model_path,
              const std::string &model_meta_path,
              const scraper::InsertOptions &opts) -> ScraperPy & {
             scraper::EidosAutoSpec spec;
             spec.model_id = model_id;
             spec.key = key;
             spec.mode = mode;
             spec.top_k = top_k;
             spec.similarity = similarity;
             spec.simhash_hamming = simhash_hamming;
             spec.min_entropy = min_entropy;
             spec.ignore_hashed_classes = ignore_hashed_classes;
             spec.keep_all_attrs = keep_all_attrs;
             spec.iterative_full_page = iterative_full_page;
             spec.dedup_mirror_attrs = dedup_mirror_attrs;
             spec.wanted_seeds = seeds;
             if (!labeled_seeds.is_none()) {
               for (const auto &item : labeled_seeds.cast<py::dict>()) {
                 spec.labeled_seeds[item.first.cast<std::string>()] =
                     item.second.cast<std::vector<std::string>>();
               }
             }
             spec.bind = py_opt_json(bind);
             spec.normalize = normalize;
             spec.base_url = base_url;
             spec.include_regions = include_regions;
             spec.bipartite_slots = bipartite_slots;
             spec.refit_on_drift = refit_on_drift;
             spec.max_refits = max_refits;
             spec.warmup_docs = warmup_docs;
             spec.context = py_to_eidos_context(context, context_merge);
             spec.diag = py_to_eidos_diag(strict, diag_key, diag);
             spec.css = py_to_eidos_css(css);
             spec.ablation = py_to_eidos_ablation(ablation);
             spec.save_model_key = save_model_key;
             spec.model_path = model_path;
             spec.model_meta_path = model_meta_path;
             return self.EidosAuto(std::move(spec), opts);
           },
           py::arg("model_id") = "", py::arg("key") = "",
           py::arg("mode") = "auto", py::arg("top_k") = 1,
           py::arg("similarity") = 0.65f, py::arg("simhash_hamming") = 12,
           py::arg("min_entropy") = 0.05f,
           py::arg("ignore_hashed_classes") = true,
           py::arg("keep_all_attrs") = false,
           py::arg("iterative_full_page") = false,
           py::arg("dedup_mirror_attrs") = true,
           py::arg("seeds") = std::vector<std::string>{},
           py::arg("labeled_seeds") = py::none(), py::arg("bind") = py::none(),
           py::arg("normalize") = false, py::arg("base_url") = "",
           py::arg("include_regions") = false,
           py::arg("bipartite_slots") = false,
           py::arg("refit_on_drift") = true, py::arg("max_refits") = 3,
           py::arg("warmup_docs") = 1, py::arg("context") = py::none(),
           py::arg("context_merge") = true, py::arg("strict") = false,
           py::arg("diag_key") = "", py::arg("diag") = py::none(),
           py::arg("css") = py::none(), py::arg("ablation") = py::none(),
           py::arg("save_model_key") = "", py::arg("model_path") = "",
           py::arg("model_meta_path") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("eidos_inspect",
           [](ScraperPy &self, const py::object &model,
              const std::string &key, const std::string &model_id,
              const std::string &model_path, bool normalize,
              const std::string &base_url, bool bipartite_slots,
              const py::object &css,
              const scraper::InsertOptions &opts) -> ScraperPy & {
             scraper::EidosInspectSpec spec;
             if (!model.is_none()) {
               spec.model = py::isinstance<py::dict>(model)
                                ? python_to_json(model).to_string()
                                : model.cast<std::string>();
             }
             spec.key = key;
             spec.model_id = model_id;
             spec.model_path = model_path;
             spec.normalize = normalize;
             spec.base_url = base_url;
             spec.bipartite_slots = bipartite_slots;
             spec.css = py_to_eidos_css(css);
             return self.EidosInspect(std::move(spec), opts);
           },
           py::arg("model") = py::none(), py::arg("key") = "",
           py::arg("model_id") = "", py::arg("model_path") = "",
           py::arg("normalize") = false, py::arg("base_url") = "",
           py::arg("bipartite_slots") = false, py::arg("css") = py::none(),
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("eidos_distill",
           [](ScraperPy &self, const std::string &key,
              const std::string &format, uint32_t top_k,
              uint32_t max_instances, uint32_t max_text, size_t max_bytes,
              bool ignore_hashed_classes, const py::object &context,
              bool context_merge, const py::object &css, bool cetd,
              const scraper::InsertOptions &opts) -> ScraperPy & {
             scraper::EidosDistillSpec spec;
             spec.key = key;
             spec.format = format;
             spec.top_k = top_k;
             spec.max_instances = max_instances;
             spec.max_text = max_text;
             spec.max_bytes = max_bytes;
             spec.ignore_hashed_classes = ignore_hashed_classes;
             spec.cetd = cetd;
             spec.context = py_to_eidos_context(context, context_merge);
             spec.css = py_to_eidos_css(css);
             return self.EidosDistill(std::move(spec), opts);
           },
           py::arg("key") = "", py::arg("format") = "html",
           py::arg("top_k") = 3, py::arg("max_instances") = 2,
           py::arg("max_text") = 120, py::arg("max_bytes") = 16384,
           py::arg("ignore_hashed_classes") = true,
           py::arg("context") = py::none(), py::arg("context_merge") = true,
           py::arg("css") = py::none(), py::arg("cetd") = false,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
#endif
      .def("extract_meta", &ScraperPy::ExtractMeta, py::arg("key") = "meta",
           py::arg("include_json_ld") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("index_json_ld") = false,
           py::arg("format") = "raw", py::arg("resolve_urls") = false,
           py::arg("base_url") = "",
           py::return_value_policy::reference_internal)
      .def("rdfa", &ScraperPy::Rdfa, py::arg("key") = "",
           py::arg("resolve_urls") = false, py::arg("base_url") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "spec",
           py::return_value_policy::reference_internal)
      .def("microformats", &ScraperPy::Microformats, py::arg("key") = "",
           py::arg("base_url") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "spec",
           py::return_value_policy::reference_internal)
      .def("coins", &ScraperPy::Coins, py::arg("key") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "spec",
           py::return_value_policy::reference_internal)
      .def("format_metadata", &ScraperPy::FormatMetadata,
           py::arg("profile") = "common", py::arg("source_key") = "meta",
           py::arg("target_key") = "",
           py::return_value_policy::reference_internal)
      .def("parse_date", &ScraperPy::ParseDate, py::arg("fmt") = "",
           py::arg("output") = "iso", py::arg("key") = "",
           py::arg("tz") = "UTC", py::arg("opts") = scraper::InsertOptions{},
           py::arg("now") = "", py::return_value_policy::reference_internal)
      .def("unicode_normalize", &ScraperPy::UnicodeNormalize,
           py::arg("form") = "NFC", py::return_value_policy::reference_internal)
      .def("strip_accents", &ScraperPy::StripAccents,
           py::return_value_policy::reference_internal)
      .def("fuzzy_filter", &ScraperPy::FuzzyFilter, py::arg("query"),
           py::arg("threshold") = 0.8, py::arg("algo") = "jaro_winkler",
           py::arg("case_sensitive") = false, py::arg("sort_by_score") = false,
           py::return_value_policy::reference_internal)
      .def("similarity", &ScraperPy::Similarity, py::arg("query"),
           py::arg("algo") = "jaro_winkler", py::arg("case_sensitive") = false,
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("save", &ScraperPy::Save, py::arg("name"),
           py::return_value_policy::reference_internal)
      .def("restore", &ScraperPy::Restore, py::arg("name"),
           py::return_value_policy::reference_internal)
      .def(
          "coalesce_keys",
          [](ScraperPy &self, const py::dict &mapping,
             bool drop_sources) -> ScraperPy & {
            std::vector<scraper::CoalesceKeysStep::Rule> rules;
            rules.reserve(mapping.size());
            for (const auto &item : mapping) {
              rules.emplace_back(
                  item.first.cast<std::string>(),
                  py_str_or_list(
                      py::reinterpret_borrow<py::object>(item.second)));
            }
            return self.CoalesceKeys(std::move(rules), drop_sources);
          },
          py::arg("mapping"), py::arg("drop_sources") = true,
          py::return_value_policy::reference_internal)
      .def("unflatten_keys", &ScraperPy::UnflattenKeys,
           py::arg("separator") = ".",
           py::return_value_policy::reference_internal)
      .def("json_pointer", &ScraperPy::JsonPointer, py::arg("pointer"),
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("json_merge_patch", &ScraperPy::JsonMergePatch,
           py::arg("patch_json"), py::return_value_policy::reference_internal)
      .def("json_patch", &ScraperPy::JsonPatch, py::arg("patch_json"),
           py::return_value_policy::reference_internal)
      .def("group_by", &ScraperPy::GroupBy, py::arg("array_key"),
           py::arg("by_key"), py::arg("out_key") = "",
           py::return_value_policy::reference_internal)
      .def("format_date", &ScraperPy::FormatDate,
           py::arg("fmt") = "%Y-%m-%dT%H:%M:%SZ", py::arg("tz") = "UTC",
           py::arg("input_fmt") = "", py::arg("key") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("parse_price", &ScraperPy::ParsePrice, py::arg("key") = "",
           py::arg("prefix") = "", py::arg("default_currency") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("parse_bytes", &ScraperPy::ParseBytes, py::arg("unit") = "bytes",
           py::arg("key") = "", py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def(
          "query_params",
          [](ScraperPy &self, const py::object &mapping,
             const std::string &default_val) -> ScraperPy & {
            std::vector<scraper::QueryParamsStep::ParamMapping> pairs;
            if (py::isinstance<py::dict>(mapping)) {
              for (const auto &item : mapping.cast<py::dict>()) {
                pairs.emplace_back(item.first.cast<std::string>(),
                                   item.second.cast<std::string>());
              }
            } else {
              for (const auto &p : py_str_or_list(mapping)) {
                pairs.emplace_back(p, p);
              }
            }
            return self.QueryParams(std::move(pairs), default_val);
          },
          py::arg("mapping"), py::arg("default_val") = "",
          py::return_value_policy::reference_internal)
      .def(
          "map_values",
          [](ScraperPy &self, const py::dict &mapping,
             std::optional<std::string> default_val) -> ScraperPy & {
            absl::flat_hash_map<std::string, std::string> map;
            map.reserve(mapping.size());
            for (const auto &item : mapping) {
              map.emplace(item.first.cast<std::string>(),
                          item.second.cast<std::string>());
            }
            return self.MapValues(std::move(map), std::move(default_val));
          },
          py::arg("mapping"), py::arg("default_val") = std::nullopt,
          py::return_value_policy::reference_internal)
      .def("skip_if_exists", &ScraperPy::SkipIfExists, py::arg("selector"),
           py::return_value_policy::reference_internal)
      .def("skip_if_empty", &ScraperPy::SkipIfEmpty,
           py::return_value_policy::reference_internal)
      .def("abort_if_exists", &ScraperPy::AbortIfExists, py::arg("selector"),
           py::arg("key") = "", py::arg("reason") = "",
           py::return_value_policy::reference_internal)
      .def(
          "include",
          [](ScraperPy &self, const ScraperPy &other) -> ScraperPy & {
            return self.Include(other);
          },
          py::arg("other"), py::return_value_policy::reference_internal)
      .def(
          "tee",
          [](const py::object &self_obj, const py::object &fn) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::Tee, fn);
          },
          py::arg("fn") = py::none())
      .def(
          "each",
          [](const py::object &self_obj, const std::string &selector,
             const py::object &fn, const std::string &key) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::Each, fn,
                                     selector, key);
          },
          py::arg("selector"), py::arg("fn") = py::none(), py::arg("key") = "")
      .def(
          "when_exists",
          [](const py::object &self_obj, const std::string &selector,
             const py::object &fn, bool negate) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::WhenExists,
                                     fn, selector, "", negate);
          },
          py::arg("selector"), py::arg("fn") = py::none(),
          py::arg("negate") = false)
      .def(
          "unless_exists",
          [](const py::object &self_obj, const std::string &selector,
             const py::object &fn) -> py::object {
            return run_or_open_block(
                self_obj, PyBlockContext::Kind::UnlessExists, fn, selector);
          },
          py::arg("selector"), py::arg("fn") = py::none())
      .def(
          "when_match",
          [](const py::object &self_obj, const std::string &pattern,
             const py::object &fn, bool negate,
             const std::optional<std::string> &flags) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::WhenMatch,
                                     fn, pattern, "", negate, flags);
          },
          py::arg("pattern"), py::arg("fn") = py::none(),
          py::arg("negate") = false, py::arg("flags") = std::nullopt)
      .def(
          "finalize",
          [](const py::object &self_obj, const py::object &fn) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::Finalize,
                                     fn);
          },
          py::arg("fn") = py::none())
      .def(
          "use",
          [](const py::object &self_obj, const py::function &fn) -> py::object {
            fn(self_obj);
            return self_obj;
          },
          py::arg("fn"))
      .def("unescape_html", &ScraperPy::UnescapeHtml,
           py::return_value_policy::reference_internal)
      .def("parse_srcset", &ScraperPy::ParseSrcset, py::arg("mode") = "largest",
           py::return_value_policy::reference_internal)
      .def("css_url", &ScraperPy::CssUrl,
           py::return_value_policy::reference_internal)
      .def("decode_cf_email", &ScraperPy::DecodeCfEmail,
           py::return_value_policy::reference_internal)
      .def("rot13", &ScraperPy::Rot13,
           py::return_value_policy::reference_internal)
      .def("reverse_text", &ScraperPy::ReverseText,
           py::return_value_policy::reference_internal)
      .def("visible_text", &ScraperPy::VisibleText,
           py::return_value_policy::reference_internal)
      .def(
          "parse_devalue",
          [](ScraperPy &self, const std::string &objname, bool strict)
              -> ScraperPy & { return self.ParseDevalue(objname, strict); },
          py::arg("objname") = "", py::arg("strict") = true,
          py::return_value_policy::reference_internal)
      .def(
          "parse_rsc",
          [](ScraperPy &self, const std::string &objname, bool strict)
              -> ScraperPy & { return self.ParseRsc(objname, strict); },
          py::arg("objname") = "", py::arg("strict") = true,
          py::return_value_policy::reference_internal)
      .def(
          "parse_m3u8",
          [](ScraperPy &self, const std::string &objname, bool strict)
              -> ScraperPy & { return self.ParseM3u8(objname, strict); },
          py::arg("objname") = "", py::arg("strict") = true,
          py::return_value_policy::reference_internal)
#ifdef XSEL_USE_AES
      .def(
          "decrypt_aes128",
          [](ScraperPy &self, const std::string &key, const std::string &iv,
             const std::string &encoding, bool unpad) -> ScraperPy & {
            return self.DecryptAes128(key, iv, encoding, unpad);
          },
          py::arg("key"), py::arg("iv") = "", py::arg("encoding") = "raw",
          py::arg("unpad") = true, py::return_value_policy::reference_internal)
#endif
#ifdef XSEL_USE_PHONE
      .def(
          "format_phone",
          [](ScraperPy &self, const std::string &default_country,
             const std::string &style, bool drop_invalid) -> ScraperPy & {
            return self.FormatPhone(default_country, style, drop_invalid);
          },
          py::arg("default_country") = "US", py::arg("style") = "e164",
          py::arg("drop_invalid") = true,
          py::return_value_policy::reference_internal)
      .def(
          "extract_phones",
          [](ScraperPy &self, const std::string &default_country,
             const std::string &style, bool deduplicate) -> ScraperPy & {
            return self.ExtractPhones(default_country, style, deduplicate);
          },
          py::arg("default_country") = "US", py::arg("style") = "e164",
          py::arg("deduplicate") = true,
          py::return_value_policy::reference_internal)
#endif
      ;

#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
  m.def(
      "eidos_fit_documents",
      [](const std::vector<std::string> &html_docs, const std::string &mode,
         uint32_t top_k, float similarity, uint8_t simhash_hamming,
         float min_entropy, bool ignore_hashed_classes, bool keep_all_attrs,
         bool iterative_full_page, bool dedup_mirror_attrs,
         const std::vector<std::string> &seeds, const py::object &labeled_seeds,
         const py::object &bind, const py::object &context, bool context_merge,
         const py::object &css, const py::object &ablation,
         const std::string &model_path, const std::string &model_meta_path) {
        scraper::EidosFitSpec spec;
        spec.mode = mode;
        spec.top_k = top_k;
        spec.similarity = similarity;
        spec.simhash_hamming = simhash_hamming;
        spec.min_entropy = min_entropy;
        spec.ignore_hashed_classes = ignore_hashed_classes;
        spec.keep_all_attrs = keep_all_attrs;
        spec.iterative_full_page = iterative_full_page;
        spec.dedup_mirror_attrs = dedup_mirror_attrs;
        spec.wanted_seeds = seeds;
        if (!labeled_seeds.is_none()) {
          for (const auto &item : labeled_seeds.cast<py::dict>()) {
            spec.labeled_seeds[item.first.cast<std::string>()] =
                item.second.cast<std::vector<std::string>>();
          }
        }
        spec.bind = py_opt_json(bind);
        spec.context = py_to_eidos_context(context, context_merge);
        spec.css = py_to_eidos_css(css);
        spec.ablation = py_to_eidos_ablation(ablation);
        spec.model_path = model_path;
        spec.model_meta_path = model_meta_path;
        return scraper::eidos_api::fit_documents(html_docs, spec);
      },
      py::arg("html_docs"), py::arg("mode") = "auto", py::arg("top_k") = 1,
      py::arg("similarity") = 0.65f, py::arg("simhash_hamming") = 12,
      py::arg("min_entropy") = 0.05f, py::arg("ignore_hashed_classes") = true,
      py::arg("keep_all_attrs") = false, py::arg("iterative_full_page") = false,
      py::arg("dedup_mirror_attrs") = true,
      py::arg("seeds") = std::vector<std::string>{},
      py::arg("labeled_seeds") = py::none(), py::arg("bind") = py::none(),
      py::arg("context") = py::none(), py::arg("context_merge") = true,
      py::arg("css") = py::none(), py::arg("ablation") = py::none(),
      py::arg("model_path") = "", py::arg("model_meta_path") = "");
  m.def(
      "eidos_export_xsel2_spec",
      [](const py::object &model) {
        const std::string mstr = py::isinstance<py::dict>(model)
                                     ? python_to_json(model).to_string()
                                     : model.cast<std::string>();
        return scraper::eidos_api::export_xsel2_spec(mstr);
      },
      py::arg("model"));
  m.def(
      "eidos_export_schema",
      [](const py::object &model, const std::string &format) {
        const std::string mstr = py::isinstance<py::dict>(model)
                                     ? python_to_json(model).to_string()
                                     : model.cast<std::string>();
        return scraper::eidos_api::export_schema(mstr, format);
      },
      py::arg("model"), py::arg("format") = "json_schema");
  m.def(
      "eidos_emit_template",
      [](const py::object &model, const std::string &dialect) {
        const std::string mstr = py::isinstance<py::dict>(model)
                                     ? python_to_json(model).to_string()
                                     : model.cast<std::string>();
        return scraper::eidos_api::emit_template(mstr, dialect);
      },
      py::arg("model"), py::arg("dialect") = "jinja2");
  m.def(
      "eidos_inspect",
      [](const py::object &model, const std::string &html, bool normalize,
         const std::string &base_url, bool bipartite_slots,
         const py::object &css) {
        const std::string mstr = py::isinstance<py::dict>(model)
                                     ? python_to_json(model).to_string()
                                     : model.cast<std::string>();
        return scraper::eidos_api::inspect_html(mstr, html, normalize, base_url,
                                                bipartite_slots,
                                                py_to_eidos_css(css));
      },
      py::arg("model"), py::arg("html"), py::arg("normalize") = false,
      py::arg("base_url") = "", py::arg("bipartite_slots") = false,
      py::arg("css") = py::none());
#endif

}

} // namespace xsel::python
