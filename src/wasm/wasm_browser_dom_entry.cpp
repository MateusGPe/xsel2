#include "cli/cli_common.hpp"
#include "common/json_utils.hpp"
#include "scraper/dsl/step_registry.hpp"
#include "scraper/dsl/value.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include "wasm/wasm_common.hpp"
#ifdef XSEL_ENABLE_DEBUG_TRACE
#include "xsel_debug/debug_steps.hpp"
#include "xsel_debug/step_trace.hpp"
#endif
#include <emscripten/bind.h>
#include <emscripten/val.h>
#include <jsoncons/json.hpp>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using xsel::wasm::dump_envelope;
using xsel::wasm::elapsed_since;
using xsel::wasm::make_envelope;

scraper::dsl::DslValue json_to_dsl_value(const jsoncons::json &j) {
  using scraper::dsl::DslValue;
  if (j.is_null()) {
    return DslValue(std::monostate{});
  }
  if (j.is_bool()) {
    return DslValue(j.as<bool>());
  }
  if (j.is_int64()) {
    const int64_t v = j.as<int64_t>();
    if (v >= std::numeric_limits<int>::min() &&
        v <= std::numeric_limits<int>::max()) {
      return DslValue(static_cast<int>(v));
    }
    return DslValue(static_cast<double>(v));
  }
  if (j.is_uint64()) {
    const uint64_t v = j.as<uint64_t>();
    if (v <= static_cast<uint64_t>(std::numeric_limits<int>::max())) {
      return DslValue(static_cast<int>(v));
    }
    return DslValue(static_cast<double>(v));
  }
  if (j.is_double()) {
    return DslValue(j.as<double>());
  }
  if (j.is_string()) {
    return DslValue(j.as<std::string>());
  }
  if (j.is_array()) {
    std::vector<DslValue> vec;
    vec.reserve(j.size());
    for (const auto &item : j.array_range()) {
      vec.push_back(json_to_dsl_value(item));
    }
    return DslValue(std::move(vec));
  }
  if (j.is_object()) {
    DslValue::ObjectType obj;
    obj.reserve(j.size());
    for (const auto &kv : j.object_range()) {
      obj.emplace_back(std::string(kv.key()), json_to_dsl_value(kv.value()));
    }
    return DslValue(std::move(obj));
  }
  return DslValue(std::monostate{});
}

scraper::dsl::DslArgList parse_dsl_args(const std::string &positional_json,
                                        const std::string &named_json) {
  scraper::dsl::DslArgList args;
  if (!positional_json.empty()) {
    jsoncons::json pos = jsoncons::json::parse(positional_json);
    if (!pos.is_array()) {
      throw std::runtime_error("Positional args must be a JSON array.");
    }
    args.positional.reserve(pos.size());
    for (const auto &item : pos.array_range()) {
      args.positional.push_back(json_to_dsl_value(item));
    }
  }
  if (!named_json.empty()) {
    jsoncons::json named = jsoncons::json::parse(named_json);
    if (!named.is_object()) {
      throw std::runtime_error("Named args must be a JSON object.");
    }
    for (const auto &kv : named.object_range()) {
      args.named.insert_or_assign(std::string(kv.key()),
                                  json_to_dsl_value(kv.value()));
    }
  }
  return args;
}

void parse_step_input(const std::string &input_json,
                      std::vector<std::string> &values,
                      jsoncons::json &dict) {
  values.clear();
  dict = jsoncons::json::object();
  if (input_json.empty()) {
    return;
  }
  jsoncons::json parsed = jsoncons::json::parse(input_json);
  if (parsed.is_null()) {
    return;
  }
  if (parsed.is_string()) {
    values.push_back(parsed.as<std::string>());
    return;
  }
  if (parsed.is_array()) {
    values.reserve(parsed.size());
    for (const auto &item : parsed.array_range()) {
      values.push_back(xsel::common::json_to_string(item));
    }
    return;
  }
  if (parsed.is_object()) {
    if (parsed.contains("values")) {
      const auto &v = parsed["values"];
      if (v.is_array()) {
        for (const auto &item : v.array_range()) {
          values.push_back(xsel::common::json_to_string(item));
        }
      } else if (!v.is_null()) {
        values.push_back(xsel::common::json_to_string(v));
      }
    }
    if (parsed.contains("dict") && parsed["dict"].is_object()) {
      dict = parsed["dict"];
    } else if (!parsed.contains("values") && !parsed.contains("dict")) {
      dict = std::move(parsed);
    }
    return;
  }
  values.push_back(xsel::common::json_to_string(parsed));
}

jsoncons::json run_dsl_scrapers_dom(
    absl::flat_hash_map<std::string, scraper::ScraperBuilder> &scrapers,
    std::string_view scraper_name, Document &doc) {
  if (scrapers.empty()) {
    throw std::runtime_error("No scrapers found in DSL.");
  }
  if (!scraper_name.empty()) {
    auto it = scrapers.find(scraper_name);
    if (it == scrapers.end()) {
      throw std::runtime_error("Scraper '" + std::string(scraper_name) +
                               "' not found.");
    }
    jsoncons::json out = jsoncons::json::object();
    it->second.scrape_document(doc, out, scraper_name);
    return out;
  }
  if (scrapers.size() == 1) {
    jsoncons::json out = jsoncons::json::object();
    scrapers.begin()->second.scrape_document(doc, out,
                                             scrapers.begin()->first);
    return out;
  }
  jsoncons::json all = jsoncons::json::object();
  for (auto &[name, builder] : scrapers) {
    jsoncons::json out = jsoncons::json::object();
    builder.scrape_document(doc, out, name);
    all.insert_or_assign(name, std::move(out));
  }
  return all;
}

#ifdef XSEL_ENABLE_DEBUG_TRACE
jsoncons::json run_dsl_with_trace_dom(const std::string &dsl,
                                      const std::string &scraper_name,
                                      Document &doc,
                                      jsoncons::json &trace_out) {
  xsel_debug::register_debug_dsl_steps();
  xsel_debug::DslDebugParser parser;
  auto parsed = parser.parse(dsl, "<wasm>");
  if (parsed.scrapers.empty()) {
    throw std::runtime_error("No scrapers found in DSL.");
  }

  xsel_debug::StepDebugConfig cfg;
  cfg.enabled = true;

  auto run_one = [&](const std::string &name, scraper::Scraper &sc,
                     jsoncons::json &out_obj) {
    xsel_debug::StepDebugSession session;
    session.set_config(cfg);
    xsel_debug::ScraperInstrumenter::instrument(sc, session, &parsed.loc_map);
    session.run(sc, doc, out_obj, name);
    return session.report().to_json();
  };

  if (!scraper_name.empty()) {
    auto it = parsed.scrapers.find(scraper_name);
    if (it == parsed.scrapers.end()) {
      throw std::runtime_error("Scraper not found: " + scraper_name);
    }
    jsoncons::json out = jsoncons::json::object();
    trace_out = run_one(it->first, it->second, out);
    return out;
  }

  if (parsed.scrapers.size() == 1) {
    auto it = parsed.scrapers.begin();
    jsoncons::json out = jsoncons::json::object();
    trace_out = run_one(it->first, it->second, out);
    return out;
  }

  jsoncons::json combined = jsoncons::json::object();
  jsoncons::json root_children = jsoncons::json::array();
  jsoncons::json combined_events = jsoncons::json::array();
  uint64_t total_ns = 0;

  for (auto &[name, sc] : parsed.scrapers) {
    jsoncons::json sub_out = jsoncons::json::object();
    jsoncons::json rep = run_one(name, sc, sub_out);
    combined.insert_or_assign(name, std::move(sub_out));
    if (rep.contains("total_duration_ns")) {
      total_ns += rep["total_duration_ns"].as<uint64_t>();
    }
    if (rep.contains("root")) {
      jsoncons::json node = rep["root"];
      node.insert_or_assign("kind", "scraper");
      node.insert_or_assign("name", name);
      root_children.push_back(std::move(node));
    }
    if (rep.contains("events") && rep["events"].is_array()) {
      for (const auto &ev : rep["events"].array_range()) {
        combined_events.push_back(ev);
      }
    }
  }

  jsoncons::json root = jsoncons::json::object();
  root.insert_or_assign("kind", "root");
  root.insert_or_assign("name", "scrapers");
  root.insert_or_assign("duration_ns", total_ns);
  root.insert_or_assign("children", std::move(root_children));

  trace_out = jsoncons::json::object();
  trace_out.insert_or_assign("total_duration_ns", total_ns);
  trace_out.insert_or_assign("root", std::move(root));
  trace_out.insert_or_assign("events", std::move(combined_events));
  return combined;
}
#endif

template <typename Fn> std::string run_with_envelope(Fn &&fn) {
  const auto start = std::chrono::steady_clock::now();
  try {
    return fn(start);
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  } catch (...) {
    return make_envelope(false, "", "Unknown C++ exception",
                         elapsed_since(start));
  }
}

lxq::browser::BrowserAttachOptions
parse_attach_options(emscripten::val options, bool persistent_defaults) {
  lxq::browser::BrowserAttachOptions opts;
  opts.observe_mutations = persistent_defaults;
  opts.auto_sync = persistent_defaults;
  opts.pierce_shadow_dom = false;
  opts.skip_script_style = false;
  opts.skip_svg = false;
  opts.skip_whitespace_text = false;
  if (options.isUndefined() || options.isNull()) {
    return opts;
  }
  if (options.isTrue() || options.isFalse()) {
    opts.observe_mutations = options.as<bool>();
    return opts;
  }
  auto read_bool = [&](const char *key, bool fallback) {
    emscripten::val v = options[key];
    return (v.isUndefined() || v.isNull()) ? fallback : v.as<bool>();
  };
  opts.observe_mutations = read_bool("observeMutations", opts.observe_mutations);
  opts.pierce_shadow_dom = read_bool("pierceShadowDom", opts.pierce_shadow_dom);
  opts.auto_sync = read_bool("autoSync", opts.auto_sync);
  opts.skip_script_style =
      read_bool("skipScriptStyle", opts.skip_script_style);
  opts.skip_svg = read_bool("skipSvg", opts.skip_svg);
  opts.skip_whitespace_text =
      read_bool("skipWhitespaceText", opts.skip_whitespace_text);
  return opts;
}

Document attach_browser_doc(
    emscripten::val dom_node,
    emscripten::val options = emscripten::val::undefined()) {
  return Document::fromBrowserDom(dom_node, parse_attach_options(options, true));
}

Document attach_oneshot_doc(
    emscripten::val dom_node,
    emscripten::val options = emscripten::val::undefined()) {
  return Document::fromBrowserDom(dom_node,
                                  parse_attach_options(options, false));
}

jsoncons::json execute_dsl_doc(Document &doc, const std::string &dsl,
                               const std::string &scraper_name) {
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  return run_dsl_scrapers_dom(scrapers, scraper_name, doc);
}

jsoncons::json execute_selector_doc(Document &doc,
                                    const std::string &selector) {
  if (selector.empty()) {
    throw std::runtime_error("CSS selector cannot be empty.");
  }
  auto builder = xsel::cli::make_quick_selector_builder(selector);
  jsoncons::json out = jsoncons::json::object();
  builder.scrape_document(doc, out, "selector");
  return out;
}

void parse_pipeline_builder(const std::string &steps_json,
                            scraper::ScraperBuilder &builder) {
  jsoncons::json steps = jsoncons::json::parse(steps_json);
  if (!steps.is_array()) {
    throw std::runtime_error("Pipeline steps must be a JSON array.");
  }
  for (const auto &entry : steps.array_range()) {
    if (!entry.is_object() || !entry.contains("name") ||
        !entry["name"].is_string()) {
      throw std::runtime_error(
          "Each pipeline step must be an object with a string 'name'.");
    }
    const std::string name = entry["name"].as<std::string>();
    scraper::dsl::DslArgList args;
    if (entry.contains("args") && !entry["args"].is_null()) {
      if (!entry["args"].is_array()) {
        throw std::runtime_error("Step 'args' must be an array.");
      }
      for (const auto &a : entry["args"].array_range()) {
        args.positional.push_back(json_to_dsl_value(a));
      }
    }
    if (entry.contains("named") && !entry["named"].is_null()) {
      if (!entry["named"].is_object()) {
        throw std::runtime_error("Step 'named' must be an object.");
      }
      for (const auto &kv : entry["named"].object_range()) {
        args.named.insert_or_assign(std::string(kv.key()),
                                    json_to_dsl_value(kv.value()));
      }
    }
    scraper::dsl::apply_dsl_method(builder, name, args);
  }
}

jsoncons::json execute_pipeline_doc(Document &doc,
                                    scraper::ScraperBuilder &builder) {
  jsoncons::json out = jsoncons::json::object();
  builder.scrape_document(doc, out, "pipeline");
  return out;
}

std::string execute_dsl_trace_doc(
    Document &doc, const std::string &dsl, const std::string &scraper_name,
    bool compact, std::chrono::steady_clock::time_point start) {
#ifdef XSEL_ENABLE_DEBUG_TRACE
  jsoncons::json trace_json = jsoncons::json::object();
  const jsoncons::json out =
      run_dsl_with_trace_dom(dsl, scraper_name, doc, trace_json);
  jsoncons::json res = jsoncons::json::object();
  res.insert_or_assign("output", xsel::cli::format_json(out, compact));
  res.insert_or_assign("error", "");
  res.insert_or_assign("trace", std::move(trace_json));
  return dump_envelope(res, true, elapsed_since(start));
#else
  (void)doc;
  (void)dsl;
  (void)scraper_name;
  (void)compact;
  (void)start;
  throw std::runtime_error("Step trace requires XSEL_ENABLE_DEBUG_TRACE=ON.");
#endif
}

} // namespace

/// Reusable handle to an attached live browser DOM Document or Element.
class DomHandle {
public:
  DomHandle() = default;
  explicit DomHandle(Document doc)
      : doc_(std::make_shared<Document>(std::move(doc))) {}

  static DomHandle attach(emscripten::val dom_node) {
    return DomHandle(attach_browser_doc(dom_node));
  }

  static DomHandle attachWithOptions(emscripten::val dom_node,
                                     emscripten::val options) {
    return DomHandle(attach_browser_doc(dom_node, options));
  }

  [[nodiscard]] bool isValid() const noexcept {
    return doc_ != nullptr && doc_->isValid();
  }
  [[nodiscard]] bool isHtml() const noexcept {
    return doc_ != nullptr && doc_->isHtml();
  }
  [[nodiscard]] bool isStale() const noexcept {
    return doc_ != nullptr && doc_->isStale();
  }
  bool sync() { return doc_ != nullptr && doc_->sync(); }
  bool syncIfStale() { return doc_ != nullptr && doc_->syncIfStale(); }
  void setAutoSync(bool enabled) noexcept {
    if (doc_ != nullptr) {
      doc_->setAutoSync(enabled);
    }
  }
  [[nodiscard]] bool autoSync() const noexcept {
    return doc_ != nullptr && doc_->autoSync();
  }
  void dispose() noexcept { doc_.reset(); }

  Document &doc() {
    if (!isValid()) {
      throw std::runtime_error("DomHandle has been disposed or is invalid.");
    }
    return *doc_;
  }

private:
  std::shared_ptr<Document> doc_;
};

/// Fluent JS-callable wrapper around `scraper::ScraperBuilder`.
class JsScraper {
public:
  JsScraper() = default;

  void step(const std::string &name, const std::string &positional_json,
            const std::string &named_json) {
    const auto args = parse_dsl_args(positional_json, named_json);
    scraper::dsl::apply_dsl_method(builder_, name, args);
  }

  void setStrictJs(bool strict) noexcept { builder_.set_strict_js(strict); }
  void setJsUrl(const std::string &url) { builder_.set_js_url(url); }

  std::string scrape(emscripten::val dom_node, const std::string &scraper_name,
                     bool compact) {
    return run_with_envelope([&](auto start) {
      Document doc = attach_oneshot_doc(dom_node);
      jsoncons::json out = jsoncons::json::object();
      builder_.scrape_document(doc, out,
                               scraper_name.empty() ? "js" : scraper_name);
      return make_envelope(true, xsel::cli::format_json(out, compact), "",
                           elapsed_since(start));
    });
  }

  std::string scrapeHandle(DomHandle &handle, const std::string &scraper_name,
                           bool compact) {
    return run_with_envelope([&](auto start) {
      jsoncons::json out = jsoncons::json::object();
      builder_.scrape_document(handle.doc(), out,
                               scraper_name.empty() ? "js" : scraper_name);
      return make_envelope(true, xsel::cli::format_json(out, compact), "",
                           elapsed_since(start));
    });
  }

private:
  scraper::ScraperBuilder builder_;
};

/// Executes a DSL string against a live browser DOM node/document.
std::string run_dsl_with_options(emscripten::val dom_node,
                                 const std::string &dsl,
                                 const std::string &scraper_name, bool compact,
                                 emscripten::val attach_options) {
  return run_with_envelope([&](auto start) {
    Document doc = attach_oneshot_doc(dom_node, attach_options);
    const jsoncons::json out = execute_dsl_doc(doc, dsl, scraper_name);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  });
}

std::string run_dsl(emscripten::val dom_node, const std::string &dsl,
                    const std::string &scraper_name, bool compact) {
  return run_dsl_with_options(dom_node, dsl, scraper_name, compact,
                              emscripten::val::undefined());
}

/// Executes a DSL string against an existing `DomHandle`.
std::string run_dsl_handle(DomHandle &handle, const std::string &dsl,
                           const std::string &scraper_name, bool compact) {
  return run_with_envelope([&](auto start) {
    const jsoncons::json out =
        execute_dsl_doc(handle.doc(), dsl, scraper_name);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  });
}

/// Executes a quick CSS selector extraction against a live browser DOM node.
std::string run_selector_with_options(emscripten::val dom_node,
                                      const std::string &selector,
                                      bool compact,
                                      emscripten::val attach_options) {
  return run_with_envelope([&](auto start) {
    Document doc = attach_oneshot_doc(dom_node, attach_options);
    const jsoncons::json out = execute_selector_doc(doc, selector);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  });
}

std::string run_selector(emscripten::val dom_node, const std::string &selector,
                         bool compact) {
  return run_selector_with_options(dom_node, selector, compact,
                                   emscripten::val::undefined());
}

/// Executes a quick CSS selector extraction against an existing `DomHandle`.
std::string run_selector_handle(DomHandle &handle, const std::string &selector,
                                bool compact) {
  return run_with_envelope([&](auto start) {
    const jsoncons::json out = execute_selector_doc(handle.doc(), selector);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  });
}

/// Executes a single xsel2 step directly against in-memory values/dict.
std::string apply_step(const std::string &step_name,
                       const std::string &input_json,
                       const std::string &positional_json,
                       const std::string &named_json, bool compact) {
  return run_with_envelope([&](auto start) {
    std::vector<std::string> values;
    jsoncons::json dict;
    parse_step_input(input_json, values, dict);

    scraper::ScraperBuilder builder;
    builder.set_extractors({std::make_shared<scraper::Extractor>()});
    const auto args = parse_dsl_args(positional_json, named_json);
    scraper::dsl::apply_dsl_method(builder, step_name, args);

    scraper::ExecutionContext ctx;
    ctx.error_policy = scraper::ErrorPolicy::ThrowOnError;
    Node null_node(nullptr);
    for (const auto &ext : builder.get_extractors()) {
      for (const auto &s : ext->steps()) {
        s->apply(null_node, values, dict, ctx);
        if (ctx.skip_item || ctx.abort_scraper) {
          break;
        }
      }
    }
    for (const auto &fs : builder.get_finalize_steps()) {
      fs->apply(null_node, values, dict, ctx);
      if (ctx.abort_scraper) {
        break;
      }
    }

    jsoncons::json res = jsoncons::json::object();
    jsoncons::json vals_json = jsoncons::json::array();
    for (const auto &v : values) {
      vals_json.push_back(v);
    }
    res.insert_or_assign("values", std::move(vals_json));
    res.insert_or_assign("dict", std::move(dict));
    res.insert_or_assign("output", xsel::cli::format_json(res["dict"], compact));
    res.insert_or_assign("error", "");
    return dump_envelope(res, true, elapsed_since(start));
  });
}

/// Executes a JSON-encoded list of steps against a live DOM node or in-memory
/// values/dict (when `dom_node` is null/undefined).
std::string run_pipeline_with_options(emscripten::val dom_node,
                                      const std::string &steps_json,
                                      const std::string &input_json,
                                      bool compact,
                                      emscripten::val attach_options) {
  return run_with_envelope([&](auto start) {
    const bool has_dom = !dom_node.isNull() && !dom_node.isUndefined();
    scraper::ScraperBuilder builder;
    if (!has_dom) {
      builder.set_extractors({std::make_shared<scraper::Extractor>()});
    }
    parse_pipeline_builder(steps_json, builder);

    if (has_dom) {
      Document doc = attach_oneshot_doc(dom_node, attach_options);
      const jsoncons::json out = execute_pipeline_doc(doc, builder);
      return make_envelope(true, xsel::cli::format_json(out, compact), "",
                           elapsed_since(start));
    }

    std::vector<std::string> values;
    jsoncons::json dict;
    parse_step_input(input_json, values, dict);

    scraper::ExecutionContext ctx;
    ctx.error_policy = scraper::ErrorPolicy::ThrowOnError;
    Node null_node(nullptr);
    for (const auto &ext : builder.get_extractors()) {
      for (const auto &s : ext->steps()) {
        s->apply(null_node, values, dict, ctx);
        if (ctx.skip_item || ctx.abort_scraper) {
          break;
        }
      }
    }
    for (const auto &fs : builder.get_finalize_steps()) {
      fs->apply(null_node, values, dict, ctx);
      if (ctx.abort_scraper) {
        break;
      }
    }

    jsoncons::json res = jsoncons::json::object();
    jsoncons::json vals_json = jsoncons::json::array();
    for (const auto &v : values) {
      vals_json.push_back(v);
    }
    res.insert_or_assign("values", std::move(vals_json));
    res.insert_or_assign("dict", std::move(dict));
    res.insert_or_assign("output", xsel::cli::format_json(res["dict"], compact));
    res.insert_or_assign("error", "");
    return dump_envelope(res, true, elapsed_since(start));
  });
}

std::string run_pipeline(emscripten::val dom_node,
                         const std::string &steps_json,
                         const std::string &input_json, bool compact) {
  return run_pipeline_with_options(dom_node, steps_json, input_json, compact,
                                   emscripten::val::undefined());
}

/// Executes a JSON-encoded list of steps against an existing `DomHandle`.
std::string run_pipeline_handle(DomHandle &handle,
                                const std::string &steps_json, bool compact) {
  return run_with_envelope([&](auto start) {
    scraper::ScraperBuilder builder;
    parse_pipeline_builder(steps_json, builder);
    const jsoncons::json out = execute_pipeline_doc(handle.doc(), builder);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  });
}

/// Lists all registered DSL step methods and aliases.
std::string list_steps() {
  return run_with_envelope([&](auto start) {
    jsoncons::json methods = jsoncons::json::array();
    for (const auto &m : scraper::dsl::list_dsl_methods()) {
      methods.push_back(m);
    }
    jsoncons::json aliases = jsoncons::json::object();
    for (const auto &[alias, canonical] : scraper::dsl::list_dsl_aliases()) {
      aliases.insert_or_assign(alias, canonical);
    }
    jsoncons::json res = jsoncons::json::object();
    res.insert_or_assign("methods", std::move(methods));
    res.insert_or_assign("aliases", std::move(aliases));
    return dump_envelope(res, true, elapsed_since(start));
  });
}

/// Executes a DSL string with step-by-step trace enabled against a live DOM.
std::string run_dsl_trace(emscripten::val dom_node, const std::string &dsl,
                          const std::string &scraper_name, bool compact) {
  return run_with_envelope([&](auto start) {
    Document doc = attach_oneshot_doc(dom_node);
    return execute_dsl_trace_doc(doc, dsl, scraper_name, compact, start);
  });
}

/// Executes a DSL string with step-by-step trace enabled against a `DomHandle`.
std::string run_dsl_trace_handle(DomHandle &handle, const std::string &dsl,
                                 const std::string &scraper_name,
                                 bool compact) {
  return run_with_envelope([&](auto start) {
    return execute_dsl_trace_doc(handle.doc(), dsl, scraper_name, compact,
                                 start);
  });
}

EMSCRIPTEN_BINDINGS(xsel2_browser_dom_wasm_module) {
  emscripten::class_<DomHandle>("DomHandle")
      .class_function("attach", &DomHandle::attach)
      .class_function("attachWithOptions", &DomHandle::attachWithOptions)
      .function("isValid", &DomHandle::isValid)
      .function("isHtml", &DomHandle::isHtml)
      .function("isStale", &DomHandle::isStale)
      .function("sync", &DomHandle::sync)
      .function("syncIfStale", &DomHandle::syncIfStale)
      .function("setAutoSync", &DomHandle::setAutoSync)
      .function("autoSync", &DomHandle::autoSync)
      .function("dispose", &DomHandle::dispose);

  emscripten::class_<JsScraper>("Scraper")
      .constructor<>()
      .function("step", &JsScraper::step)
      .function("setStrictJs", &JsScraper::setStrictJs)
      .function("setJsUrl", &JsScraper::setJsUrl)
      .function("scrape", &JsScraper::scrape)
      .function("scrapeHandle", &JsScraper::scrapeHandle);

  emscripten::function("run_dsl", &run_dsl);
  emscripten::function("run_dsl_with_options", &run_dsl_with_options);
  emscripten::function("run_dsl_handle", &run_dsl_handle);
  emscripten::function("run_dsl_trace", &run_dsl_trace);
  emscripten::function("run_dsl_trace_handle", &run_dsl_trace_handle);
  emscripten::function("run_selector", &run_selector);
  emscripten::function("run_selector_with_options", &run_selector_with_options);
  emscripten::function("run_selector_handle", &run_selector_handle);
  emscripten::function("apply_step", &apply_step);
  emscripten::function("run_pipeline", &run_pipeline);
  emscripten::function("run_pipeline_with_options", &run_pipeline_with_options);
  emscripten::function("run_pipeline_handle", &run_pipeline_handle);
  emscripten::function("list_steps", &list_steps);
}
