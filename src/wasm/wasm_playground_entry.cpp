#include "cli/cli_common.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include "scraper/spec/spec_loader.hpp"
#include "scraper/spec/yaml_codec.hpp"
#include "wasm/wasm_common.hpp"
#ifdef XSEL_ENABLE_DEBUG_TRACE
#include "xsel_debug/debug_steps.hpp"
#include "xsel_debug/step_trace.hpp"
#endif
#include <emscripten/bind.h>
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using xsel::wasm::dump_envelope;
using xsel::wasm::elapsed_since;
using xsel::wasm::make_envelope;

std::string make_cli_envelope(bool ok, const std::string &stdout_str,
                              const std::string &stderr_str, int exit_code,
                              double elapsed_ms,
                              const jsoncons::json *trace_json = nullptr) {
  jsoncons::json res = jsoncons::json::object();
  res.insert_or_assign("stdout", stdout_str);
  res.insert_or_assign("stderr", stderr_str);
  res.insert_or_assign("exitCode", exit_code);
  if (trace_json != nullptr) {
    res.insert_or_assign("trace", *trace_json);
  }
  return dump_envelope(res, ok, elapsed_ms);
}

/// Tokenizes a shell-like command line string into argv tokens.
std::vector<std::string> split_command_line(std::string_view cmd) {
  std::vector<std::string> tokens;
  std::string current;
  bool in_token = false;
  char quote = '\0';

  for (size_t i = 0; i < cmd.size(); ++i) {
    const char c = cmd[i];
    if (quote != '\0') {
      if (c == quote) {
        quote = '\0';
      } else if (c == '\\' && quote == '"' && i + 1 < cmd.size()) {
        current.push_back(cmd[++i]);
      } else {
        current.push_back(c);
      }
      in_token = true;
      continue;
    }

    if (c == '\'' || c == '"') {
      quote = c;
      in_token = true;
    } else if (c == '\\' && i + 1 < cmd.size()) {
      current.push_back(cmd[++i]);
      in_token = true;
    } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      if (in_token) {
        tokens.push_back(std::move(current));
        current.clear();
        in_token = false;
      }
    } else {
      current.push_back(c);
      in_token = true;
    }
  }

  if (quote != '\0') {
    throw std::runtime_error("Unterminated quote in command line.");
  }
  if (in_token) {
    tokens.push_back(std::move(current));
  }
  return tokens;
}

std::string cli_usage_text() {
  return "xsel2 (WebAssembly) - High-Performance HTML/XML Scraping CLI\n\n"
         "Usage:\n"
         "  xsel2 (-d <file> [-n <scraper>] | -e <dsl> [-n <scraper>] | -s <css>) "
         "[--html <file|str|->] [-c] [--step-trace]\n\n"
         "Options:\n"
         "  -d, --dsl <file>       DSL buffer (any filename maps to the DSL "
         "editor)\n"
         "  -e, --eval <dsl>       Inline DSL string\n"
         "  -n, --name <scraper>   Scraper name in the .dsl file (runs all if "
         "omitted)\n"
         "  -s, --selector <css>   Quick single-selector extraction\n"
         "      --html <input>     HTML buffer (filename or '-' maps to HTML "
         "editor)\n"
         "  -c, --compact          Emit compact single-line JSON\n"
         "      --step-trace       Capture per-step execution trace JSON\n"
         "  -h, --help             Print this help message\n";
}

#ifdef XSEL_ENABLE_DEBUG_TRACE
jsoncons::json run_dsl_with_trace(const std::string &dsl,
                                  const std::string &scraper_name,
                                  const std::string &html,
                                  jsoncons::json &trace_out) {
  xsel_debug::register_debug_dsl_steps();
  xsel_debug::DslDebugParser parser;
  auto parsed = parser.parse(dsl, "<wasm>");
  if (parsed.scrapers.empty()) {
    throw std::runtime_error("No scrapers found in DSL.");
  }

  Document doc;
  if (!doc.parseMemory(html)) {
    throw std::runtime_error("Failed to parse HTML input.");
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

} // namespace

/// Executes a DSL string against HTML and returns a JSON status envelope.
std::string run_dsl(const std::string &html, const std::string &dsl,
                    const std::string &scraper_name, bool compact) {
  const auto start = std::chrono::steady_clock::now();
  try {
    scraper::dsl::DslParser parser;
    auto scrapers = parser.parse(dsl);
    const jsoncons::json out =
        xsel::cli::run_dsl_scrapers(scrapers, scraper_name, html);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  } catch (...) {
    return make_envelope(false, "", "Unknown C++ exception",
                         elapsed_since(start));
  }
}

/// Executes a quick CSS selector extraction against HTML.
std::string run_selector(const std::string &html, const std::string &selector,
                         bool compact) {
  const auto start = std::chrono::steady_clock::now();
  try {
    if (selector.empty()) {
      throw std::runtime_error("CSS selector cannot be empty.");
    }
    auto builder = xsel::cli::make_quick_selector_builder(selector);
    const jsoncons::json out = builder.scrape_from_string(html);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  } catch (...) {
    return make_envelope(false, "", "Unknown C++ exception",
                         elapsed_since(start));
  }
}

/// Executes an `xsel2` CLI command string against in-memory HTML and DSL.
std::string run_cli(const std::string &command_line, const std::string &html,
                    const std::string &dsl) {
  const auto start = std::chrono::steady_clock::now();
  try {
    const std::vector<std::string> tokens = split_command_line(command_line);
    if (tokens.empty()) {
      return make_cli_envelope(false, "", cli_usage_text(), 1,
                               elapsed_since(start));
    }

    size_t idx = (!tokens[0].empty() && tokens[0][0] != '-') ? 1 : 0;
    if (idx >= tokens.size()) {
      return make_cli_envelope(false, "", cli_usage_text(), 1,
                               elapsed_since(start));
    }

    std::string dsl_arg;
    std::string eval_arg;
    std::string scraper_name;
    std::string selector;
    std::string html_arg;
    bool has_html = false;
    bool compact = false;
    bool step_trace = false;

    auto next_val = [&](std::string_view flag) -> std::string {
      if (idx + 1 >= tokens.size()) {
        throw std::runtime_error("Missing value for flag: " +
                                 std::string(flag));
      }
      return tokens[++idx];
    };

    for (; idx < tokens.size(); ++idx) {
      const std::string &arg = tokens[idx];
      if (arg == "-h" || arg == "--help") {
        return make_cli_envelope(true, cli_usage_text(), "", 0,
                                 elapsed_since(start));
      } else if (arg == "-d" || arg == "--dsl") {
        dsl_arg = next_val(arg);
      } else if (arg == "-e" || arg == "--eval") {
        eval_arg = next_val(arg);
      } else if (arg == "-n" || arg == "--name") {
        scraper_name = next_val(arg);
      } else if (arg == "-s" || arg == "--selector") {
        selector = next_val(arg);
      } else if (arg == "--html") {
        html_arg = next_val(arg);
        has_html = true;
      } else if (arg == "-c" || arg == "--compact") {
        compact = true;
      } else if (arg == "--step-trace") {
        step_trace = true;
      } else if (arg == "--batch" || arg == "--ndjson" ||
                 arg == "--json-array" || arg == "--json-object" ||
                 arg == "--out-dir" || arg == "-j" || arg == "--threads") {
        throw std::runtime_error(
            "Batch/threading flags are not supported in the browser WASM "
            "sandbox: " +
            arg);
      } else {
        throw std::runtime_error("Unknown flag: " + arg);
      }
    }

    const int mode_count = (!dsl_arg.empty() ? 1 : 0) +
                           (!eval_arg.empty() ? 1 : 0) +
                           (!selector.empty() ? 1 : 0);
    if (mode_count > 1) {
      throw std::runtime_error(
          "--dsl, --eval, and --selector are mutually exclusive.");
    }
    if (mode_count == 0) {
      throw std::runtime_error(
          "--dsl (-d), --eval (-e), or --selector (-s) is required.");
    }

    const std::string &effective_html =
        (has_html && html_arg != "-" &&
         html_arg.find('<') != std::string::npos)
            ? html_arg
            : html;

    if (!selector.empty()) {
      auto builder = xsel::cli::make_quick_selector_builder(selector);
#ifdef XSEL_ENABLE_DEBUG_TRACE
      if (step_trace) {
        Document doc;
        if (!doc.parseMemory(effective_html)) {
          throw std::runtime_error("Failed to parse HTML input.");
        }
        xsel_debug::StepDebugSession session;
        xsel_debug::StepDebugConfig cfg;
        cfg.enabled = true;
        session.set_config(cfg);
        xsel_debug::ScraperInstrumenter::instrument(builder, session);
        jsoncons::json out = jsoncons::json::object();
        session.run(builder, doc, out, "selector");
        const jsoncons::json trace_json = session.report().to_json();
        return make_cli_envelope(true, xsel::cli::format_json(out, compact), "",
                                 0, elapsed_since(start), &trace_json);
      }
#else
      if (step_trace) {
        throw std::runtime_error(
            "--step-trace requires XSEL_ENABLE_DEBUG_TRACE=ON.");
      }
#endif
      const jsoncons::json out = builder.scrape_from_string(effective_html);
      return make_cli_envelope(true, xsel::cli::format_json(out, compact), "",
                               0, elapsed_since(start));
    }

    const std::string &effective_dsl =
        !eval_arg.empty()
            ? eval_arg
            : ((dsl_arg.find('=') != std::string::npos ||
                dsl_arg.find("Scraper") != std::string::npos)
                   ? dsl_arg
                   : dsl);

#ifdef XSEL_ENABLE_DEBUG_TRACE
    if (step_trace) {
      jsoncons::json trace_json = jsoncons::json::object();
      const jsoncons::json out = run_dsl_with_trace(
          effective_dsl, scraper_name, effective_html, trace_json);
      return make_cli_envelope(true, xsel::cli::format_json(out, compact), "",
                               0, elapsed_since(start), &trace_json);
    }
#else
    if (step_trace) {
      throw std::runtime_error(
          "--step-trace requires XSEL_ENABLE_DEBUG_TRACE=ON.");
    }
#endif

    scraper::dsl::DslParser parser;
    auto scrapers = parser.parse(effective_dsl);
    const jsoncons::json out =
        xsel::cli::run_dsl_scrapers(scrapers, scraper_name, effective_html);
    return make_cli_envelope(true, xsel::cli::format_json(out, compact), "", 0,
                             elapsed_since(start));
  } catch (const std::exception &e) {
    return make_cli_envelope(false, "", std::string("Error: ") + e.what(), 1,
                             elapsed_since(start));
  } catch (...) {
    return make_cli_envelope(false, "", "Error: Unknown C++ exception", 1,
                             elapsed_since(start));
  }
}

/// Executes a DSL string with step-by-step trace enabled and returns a JSON
/// status envelope containing `output` and `trace`.
std::string run_dsl_trace(const std::string &html, const std::string &dsl,
                          const std::string &scraper_name, bool compact) {
  const auto start = std::chrono::steady_clock::now();
  try {
#ifdef XSEL_ENABLE_DEBUG_TRACE
    jsoncons::json trace_json = jsoncons::json::object();
    const jsoncons::json out =
        run_dsl_with_trace(dsl, scraper_name, html, trace_json);
    jsoncons::json res = jsoncons::json::object();
    res.insert_or_assign("output", xsel::cli::format_json(out, compact));
    res.insert_or_assign("error", "");
    res.insert_or_assign("trace", std::move(trace_json));
    return dump_envelope(res, true, elapsed_since(start));
#else
    (void)html;
    (void)dsl;
    (void)scraper_name;
    (void)compact;
    throw std::runtime_error(
        "Step trace requires XSEL_ENABLE_DEBUG_TRACE=ON.");
#endif
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  } catch (...) {
    return make_envelope(false, "", "Unknown C++ exception",
                         elapsed_since(start));
  }
}

std::string parse_spec_json_run(const std::string &html,
                                const std::string &spec_json,
                                const std::string &scraper_name, bool compact) {
  const auto start = std::chrono::steady_clock::now();
  try {
    auto scrapers = scraper::spec::parse_scrapers_json(spec_json);
    const jsoncons::json out =
        xsel::cli::run_dsl_scrapers(scrapers, scraper_name, html);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  }
}

std::string parse_spec_yaml_run(const std::string &html,
                                const std::string &spec_yaml,
                                const std::string &scraper_name, bool compact) {
  const auto start = std::chrono::steady_clock::now();
  try {
    auto scrapers = scraper::spec::parse_scrapers_yaml(spec_yaml);
    const jsoncons::json out =
        xsel::cli::run_dsl_scrapers(scrapers, scraper_name, html);
    return make_envelope(true, xsel::cli::format_json(out, compact), "",
                         elapsed_since(start));
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  }
}

std::string dsl_to_json(const std::string &dsl, bool pretty) {
  const auto start = std::chrono::steady_clock::now();
  try {
    scraper::dsl::DslParser parser;
    auto scrapers = parser.parse(dsl);
    return make_envelope(true, scraper::spec::dump_scrapers_json(scrapers, pretty),
                         "", elapsed_since(start));
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  }
}

std::string dsl_to_yaml(const std::string &dsl) {
  const auto start = std::chrono::steady_clock::now();
  try {
    scraper::dsl::DslParser parser;
    auto scrapers = parser.parse(dsl);
    return make_envelope(true, scraper::spec::dump_scrapers_yaml(scrapers), "",
                         elapsed_since(start));
  } catch (const std::exception &e) {
    return make_envelope(false, "", e.what(), elapsed_since(start));
  }
}

EMSCRIPTEN_BINDINGS(xsel2_wasm_module) {
  emscripten::function("run_dsl", &run_dsl);
  emscripten::function("run_dsl_trace", &run_dsl_trace);
  emscripten::function("run_selector", &run_selector);
  emscripten::function("run_cli", &run_cli);
  emscripten::function("parse_spec_json", &parse_spec_json_run);
  emscripten::function("parse_spec_yaml", &parse_spec_yaml_run);
  emscripten::function("dsl_to_json", &dsl_to_json);
  emscripten::function("dsl_to_yaml", &dsl_to_yaml);
}
