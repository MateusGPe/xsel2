#include "cli/cli_common.hpp"
 #include "common/file_utils.hpp"
#include "xsel_debug/cli_stepper.hpp"
#include "xsel_debug/debug_steps.hpp"
#include "xsel_debug/step_trace.hpp"
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string read_html_input(const std::string &input) {
  if (input.empty() || input == "-") {
    std::ostringstream ss;
    ss << std::cin.rdbuf();
    return ss.str();
  }
  std::error_code ec;
  if (std::filesystem::exists(input, ec) &&
      std::filesystem::is_regular_file(input, ec)) {
    return xsel::common::read_file_bytes(input);
  }
  return input;
}

void print_usage() {
  std::cout << "xsel2-dbg - DSL & Step Execution Debugger\n\n"
            << "Usage:\n"
            << "  xsel2-dbg (-d <file> | -e <dsl>) [-n <scraper>] [--html <file|str|->]\n"
            << "            [--step-trace] [--step-trace-file <path>] [--step-debug] [--break <target>] [-c]\n";
}

} // namespace

int main(int argc, char **argv) {
  try {
    xsel_debug::register_debug_dsl_steps();

    std::string dsl_path;
    std::string dsl_eval;
    std::string scraper_name;
    std::string html_input;
    bool compact = false;
    bool step_trace = false;
    std::string step_trace_file;
    bool step_debug = false;
    std::vector<std::string> breaks;

    for (int i = 1; i < argc; ++i) {
      std::string_view arg = argv[i];
      auto need_val = [&]() -> std::string {
        if (i + 1 >= argc) {
          throw std::runtime_error("Missing value for " + std::string(arg));
        }
        return argv[++i];
      };
      if (arg == "-h" || arg == "--help") {
        print_usage();
        return 0;
      } else if (arg == "-d" || arg == "--dsl") {
        dsl_path = need_val();
      } else if (arg == "-e" || arg == "--eval") {
        dsl_eval = need_val();
      } else if (arg == "-n" || arg == "--name") {
        scraper_name = need_val();
      } else if (arg == "--html") {
        html_input = need_val();
      } else if (arg == "-c" || arg == "--compact") {
        compact = true;
      } else if (arg == "--step-trace") {
        step_trace = true;
      } else if (arg == "--step-trace-file") {
        step_trace_file = need_val();
      } else if (arg == "--step-debug") {
        step_debug = true;
      } else if (arg == "--break") {
        breaks.push_back(need_val());
        step_debug = true;
      } else {
        throw std::runtime_error("Unknown option: " + std::string(arg));
      }
    }

    if (dsl_path.empty() && dsl_eval.empty()) {
      print_usage();
      return 1;
    }
    if (!dsl_path.empty() && !dsl_eval.empty()) {
      throw std::runtime_error("Cannot specify both -d/--dsl and -e/--eval.");
    }

    xsel_debug::DslDebugParser parser;
    auto parsed = !dsl_path.empty() ? parser.parse_file(dsl_path)
                                    : parser.parse(dsl_eval, "<eval>");
    if (parsed.scrapers.empty()) {
      throw std::runtime_error("No scrapers found in DSL.");
    }
    if (scraper_name.empty() && parsed.scrapers.size() > 1) {
      throw std::runtime_error(
          "Multiple scrapers found in DSL; specify -n/--name.");
    }

    auto it = scraper_name.empty() ? parsed.scrapers.begin()
                                   : parsed.scrapers.find(scraper_name);
    if (it == parsed.scrapers.end()) {
      throw std::runtime_error("Scraper not found: " + scraper_name);
    }

    xsel_debug::StepDebugSession session;
    xsel_debug::StepDebugConfig cfg;
    cfg.enabled = true;
    cfg.step_by_step = step_debug && breaks.empty();
    for (const auto &b : breaks) {
      int line = 0;
      auto [ptr, ec] = std::from_chars(b.data(), b.data() + b.size(), line);
      if (ec == std::errc{} && ptr == b.data() + b.size()) {
        cfg.break_lines.push_back(line);
      } else {
        cfg.break_steps.push_back(b);
        cfg.break_labels.push_back(b);
      }
    }
    session.set_config(cfg);

    if (step_debug) {
      session.set_hook(std::make_shared<xsel_debug::CliStepDebugger>());
    }

    scraper::Scraper &sc = it->second;
    xsel_debug::ScraperInstrumenter::instrument(sc, session, &parsed.loc_map);

    const std::string html = read_html_input(html_input);
    Document doc;
    if (!doc.parseMemory(html)) {
      throw std::runtime_error("Failed to parse HTML input");
    }

    jsoncons::json out = jsoncons::json::object();
    session.run(sc, doc, out, it->first);

    xsel::cli::print_json(out, compact);

    if (step_trace || step_debug) {
      std::cerr << session.report().to_pretty_text() << '\n';
    }
    if (!step_trace_file.empty()) {
      std::ofstream ofs(step_trace_file);
      if (!ofs) {
        throw std::runtime_error("Cannot write trace file: " + step_trace_file);
      }
      ofs << jsoncons::pretty_print(session.report().to_json()) << '\n';
    }
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "Error: " << e.what() << '\n';
    return 1;
  }
}
