#include "cli/cli_common.hpp"
#include "cli/cli_options.hpp"
#include "cli/cli_runners.hpp"
#include "scraper/spec/spec_loader.hpp"
#include "scraper/spec/yaml_codec.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#endif

namespace {

std::vector<std::string_view> collect_args(int argc, char *argv[],
                                           std::vector<std::string> &storage) {
  std::vector<std::string_view> args;
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
  int win_argc = 0;
  LPWSTR *win_argv = CommandLineToArgvW(GetCommandLineW(), &win_argc);
  if (win_argv) {
    storage.reserve(static_cast<size_t>(win_argc));
    args.reserve(static_cast<size_t>(win_argc));
    for (int i = 0; i < win_argc; ++i) {
      int len = WideCharToMultiByte(CP_UTF8, 0, win_argv[i], -1, nullptr, 0,
                                    nullptr, nullptr);
      if (len > 1) {
        std::string s(static_cast<size_t>(len - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, win_argv[i], -1, s.data(), len, nullptr,
                            nullptr);
        storage.push_back(std::move(s));
      } else {
        storage.emplace_back();
      }
      args.emplace_back(storage.back());
    }
    LocalFree(win_argv);
    return args;
  }
#endif
  (void)storage;
  args.reserve(static_cast<size_t>(argc));
  for (int i = 0; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  return args;
}

} // namespace

int main(int argc, char *argv[]) {
  std::vector<std::string> utf8_args_storage;
  const std::vector<std::string_view> args =
      collect_args(argc, argv, utf8_args_storage);

  if (args.size() < 2) {
    xsel::cli::print_usage();
    return 1;
  }

  try {
    const xsel::cli::CliOptions opts = xsel::cli::parse_args(args);
    if (opts.help) {
      xsel::cli::print_usage();
      return 0;
    }
    xsel::cli::validate_options(opts);
    if (opts.has_pack_warc) {
#ifdef XSEL_USE_WARC
      return xsel::cli::run_pack_warc(opts);
#else
      throw std::runtime_error(
          "xsel2 was built without WARC support (XSEL_USE_WARC=OFF).");
#endif
    }
    xsel::cli::ScraperTemplate tpl = xsel::cli::build_template(opts);

    if (opts.dump_json || opts.dump_yaml) {
      if (opts.dump_json && opts.dump_yaml) {
        throw std::runtime_error(
            "--dump-json and --dump-yaml are mutually exclusive.");
      }
      if (!opts.scraper_name.empty()) {
        const auto &b = tpl.dsl_scrapers.at(opts.scraper_name);
        std::cout << (opts.dump_yaml
                          ? scraper::spec::dump_scraper_yaml(b)
                          : scraper::spec::dump_scraper_json(b, !opts.compact))
                  << '\n';
      } else {
        std::cout << (opts.dump_yaml
                          ? scraper::spec::dump_scrapers_yaml(tpl.dsl_scrapers)
                          : scraper::spec::dump_scrapers_json(tpl.dsl_scrapers,
                                                              !opts.compact))
                  << '\n';
      }
      return 0;
    }

    if (opts.has_batch) {
      return xsel::cli::run_batch(opts, tpl);
    }
    if (opts.has_warc) {
#ifdef XSEL_USE_WARC
      return xsel::cli::run_warc(opts, tpl);
#else
      throw std::runtime_error(
          "xsel2 was built without WARC support (XSEL_USE_WARC=OFF).");
#endif
    }

    const std::string html = opts.has_html
                                 ? xsel::cli::read_arg_or_file(opts.html_input)
                                 : xsel::cli::read_stream(std::cin);
    xsel::cli::print_json(tpl.run(html), opts.compact);
    xsel::cli::emit_metrics_if_requested(opts, tpl.collect_metrics());
    xsel::cli::emit_js_debug_if_requested(opts, tpl);
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "Error: " << e.what() << '\n';
    return 1;
  }
}
