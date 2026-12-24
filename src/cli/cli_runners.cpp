#include "cli/cli_runners.hpp"
#include "cli/cli_common.hpp"
#include "common/file_utils.hpp"
#include "scraper/dsl_parser.hpp"
#ifdef XSEL_USE_WARC
#include "warc/byte_source.hpp"
#include "warc/warc_pipeline.hpp"
#include "warc/warc_reader.hpp"
#include "warc/warc_record.hpp"
#include "warc/warc_writer.hpp"
#endif
#include <absl/container/flat_hash_set.h>
#include <algorithm>
#include <atomic>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace xsel::cli {

namespace fs = std::filesystem;

namespace {
struct BatchResult {
  std::string file;
  jsoncons::json data;
  std::string error;
};
} // namespace

void ScraperTemplate::set_js_url(const std::string &url) {
  if (use_selector) {
    selector_builder.set_js_url(url);
    return;
  }
  for (auto &[name, builder] : dsl_scrapers) {
    (void)name;
    builder.set_js_url(url);
  }
}

jsoncons::json ScraperTemplate::run(std::string_view html) {
  if (use_selector) {
    return selector_builder.scrape_from_string(html);
  }
  return xsel::cli::run_dsl_scrapers(dsl_scrapers, scraper_name, html);
}

scraper::ExtractionMetrics ScraperTemplate::collect_metrics() const {
  if (use_selector) {
    return selector_builder.metrics();
  }
  scraper::ExtractionMetrics total;
  if (!scraper_name.empty()) {
    auto it = dsl_scrapers.find(scraper_name);
    if (it != dsl_scrapers.end()) {
      total.add(it->second.metrics());
    }
    return total;
  }
  for (const auto &[name, builder] : dsl_scrapers) {
    (void)name;
    total.add(builder.metrics());
  }
  return total;
}

void configure_builder(scraper::ScraperBuilder &b, const CliOptions &opts) {
  if (opts.strict_js) {
    b.set_strict_js(true);
    b.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  }
  if (opts.strict_eidos) {
    b.set_strict_eidos(true);
    b.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  }
  for (const auto &ctx_file : opts.eidos_context_files) {
    b.add_eidos_context_file(ctx_file);
  }
  if (opts.max_scan_bytes > 0) {
    b.set_max_scan_bytes(opts.max_scan_bytes);
  }
  if (opts.max_digger_tokens > 0) {
    b.set_max_digger_tokens(opts.max_digger_tokens);
  }
  if (opts.js_timeout_ms > 0) {
    b.set_js_timeout_ms(opts.js_timeout_ms);
  }
  if (opts.js_memory_mb > 0) {
    b.set_js_memory_limit(opts.js_memory_mb * 1024ULL * 1024ULL);
  }
  if (!opts.js_url.empty()) {
    b.set_js_url(opts.js_url);
  }
  if (!opts.js_shim_config_json.empty()) {
    b.set_js_shim_config(scraper::js::json_to_shim_config(
        jsoncons::json::parse(opts.js_shim_config_json)));
  }
  if (opts.js_detect_mocks) {
    b.set_js_debug(scraper::js::JsDebugConfig::detect_mocks(/*echo_stderr=*/false));
  } else if (opts.js_debug) {
    auto mode = scraper::js::MissingAccessMode::LogOnly;
    if (opts.js_strict_missing) {
      mode = scraper::js::MissingAccessMode::StrictThrow;
    } else if (opts.js_auto_stub_missing) {
      mode = scraper::js::MissingAccessMode::AutoStub;
    }
    b.set_js_debug(scraper::js::JsDebugConfig::all(mode, /*echo_stderr=*/false));
  }
  for (const auto &[path, val] : opts.js_mocks) {
    b.js_mock_value(path, val);
  }
}

template <typename Fn>
void visit_template_scrapers(const ScraperTemplate &tpl, Fn &&fn) {
  if (tpl.use_selector) {
    fn(tpl.selector_builder);
  } else if (!tpl.scraper_name.empty()) {
    auto it = tpl.dsl_scrapers.find(tpl.scraper_name);
    if (it != tpl.dsl_scrapers.end()) {
      fn(it->second);
    }
  } else {
    for (const auto &[name, builder] : tpl.dsl_scrapers) {
      (void)name;
      fn(builder);
    }
  }
}

void write_json_file(const std::string &path, const jsoncons::json &j,
                     std::string_view label) {
  std::ofstream ofs{path};
  if (!ofs.is_open()) {
    throw std::runtime_error("Cannot write " + std::string(label) + ": " + path);
  }
  ofs << j.to_string() << '\n';
}

void append_js_debug_report(scraper::js::JsDebugReport &dst,
                          const scraper::js::JsDebugReport &src) {
  dst.calls.insert(dst.calls.end(), src.calls.begin(), src.calls.end());
  dst.mutations.insert(dst.mutations.end(), src.mutations.begin(),
                       src.mutations.end());
  dst.missing_accesses.insert(dst.missing_accesses.end(),
                              src.missing_accesses.begin(),
                              src.missing_accesses.end());
  dst.console_logs.insert(dst.console_logs.end(), src.console_logs.begin(),
                          src.console_logs.end());
  dst.needed_mocks.insert(dst.needed_mocks.end(), src.needed_mocks.begin(),
                          src.needed_mocks.end());
  dst.mocked_paths.insert(dst.mocked_paths.end(), src.mocked_paths.begin(),
                          src.mocked_paths.end());
  dst.dropped_entries += src.dropped_entries;
}

scraper::js::JsDebugReport collect_js_debug_report(const ScraperTemplate &tpl) {
  scraper::js::JsDebugReport merged;
  visit_template_scrapers(tpl, [&](const scraper::Scraper &s) {
    append_js_debug_report(merged, s.js_debug_report());
  });
  return merged;
}

scraper::js::JsShimState collect_js_shim_state(const ScraperTemplate &tpl) {
  scraper::js::JsShimState out;
  visit_template_scrapers(tpl, [&](const scraper::Scraper &s) {
    const auto &st = s.js_shim_state();
    for (const auto &[k, v] : st.local_storage) out.local_storage[k] = v;
    for (const auto &[k, v] : st.session_storage) out.session_storage[k] = v;
    for (const auto &[k, v] : st.cookies) out.cookies[k] = v;
    if (!st.location_href.empty()) out.location_href = st.location_href;
    if (st.history_length > 1) out.history_length = st.history_length;
    if (!st.history_state.is_null()) out.history_state = st.history_state;
    out.fetch_requests.insert(out.fetch_requests.end(),
                              st.fetch_requests.begin(), st.fetch_requests.end());
    out.beacons.insert(out.beacons.end(), st.beacons.begin(), st.beacons.end());
    for (const auto &pe : st.performance_entries.array_range()) {
      out.performance_entries.push_back(pe);
    }
    for (const auto &kv : st.window_globals.object_range()) {
      out.window_globals.insert_or_assign(kv.key(), kv.value());
    }
    for (const auto &[k, v] : st.extra) out.extra[k] = v;
  });
  return out;
}

void emit_js_debug_report(const CliOptions &opts,
                          const scraper::js::JsDebugReport &merged) {
  if (!opts.js_debug && opts.js_trace_file.empty()) {
    return;
  }
  if (!opts.js_trace_file.empty()) {
    write_json_file(opts.js_trace_file, merged.to_json(), "JS trace file");
  } else if (opts.js_debug) {
    std::cerr << "[xsel2:js_debug] calls=" << merged.calls.size()
              << " mutations=" << merged.mutations.size()
              << " missing=" << merged.missing_accesses.size()
              << " needed_mocks=" << merged.needed_mocks.size()
              << " console=" << merged.console_logs.size() << '\n';
    if (opts.js_detect_mocks) {
      for (const auto &nm : merged.needed_mocks) {
        std::cerr << "[xsel2:needed_mock] (" << nm.kind << " x" << nm.count
                  << ") dsl=" << nm.suggested_dsl
                  << " | cli=" << nm.suggested_cli << '\n';
      }
    }
  }
}

void emit_js_debug_if_requested(const CliOptions &opts,
                                const ScraperTemplate &tpl) {
  if (opts.js_debug || !opts.js_trace_file.empty()) {
    emit_js_debug_report(opts, collect_js_debug_report(tpl));
  }
  if (opts.js_shim_state || !opts.js_state_file.empty()) {
    jsoncons::json sj = collect_js_shim_state(tpl).to_json();
    if (!opts.js_state_file.empty()) {
      write_json_file(opts.js_state_file, sj, "JS shim state file");
    } else {
      std::cerr << "[xsel2:js_shim_state] " << sj.to_string() << '\n';
    }
  }
}

void emit_metrics_if_requested(const CliOptions &opts,
                               const scraper::ExtractionMetrics &metrics) {
  if (!opts.emit_metrics && opts.metrics_file.empty()) {
    return;
  }
  const jsoncons::json mj = metrics.to_json();
  if (opts.emit_metrics) {
    std::cerr << mj.to_string() << '\n';
  }
  if (!opts.metrics_file.empty()) {
    write_json_file(opts.metrics_file, mj, "metrics file");
  }
}

ScraperTemplate build_template(const CliOptions &opts) {
  ScraperTemplate tpl;
  tpl.scraper_name = opts.scraper_name;
  if (!opts.selector.empty()) {
    tpl.use_selector = true;
    tpl.selector_builder = xsel::cli::make_quick_selector_builder(opts.selector);
    configure_builder(tpl.selector_builder, opts);
    return tpl;
  }

  scraper::dsl::DslParser parser;
  tpl.dsl_scrapers = opts.has_eval ? parser.parse(opts.dsl_eval)
                                   : parser.parse_file(opts.dsl_path);
  if (tpl.dsl_scrapers.empty()) {
    throw std::runtime_error(opts.has_eval ? "No scrapers found in DSL."
                                           : "No scrapers found in DSL file.");
  }
  if (!opts.scraper_name.empty() &&
      !tpl.dsl_scrapers.contains(opts.scraper_name)) {
    throw std::runtime_error("Scraper '" + opts.scraper_name + "' not found.");
  }
  for (auto &[name, builder] : tpl.dsl_scrapers) {
    (void)name;
    configure_builder(builder, opts);
  }
  return tpl;
}

size_t resolve_worker_count(int threads_arg,
                            size_t max_workers = std::numeric_limits<size_t>::max()) {
  size_t requested = static_cast<size_t>(threads_arg);
  if (requested == 0) {
    requested = std::thread::hardware_concurrency();
    if (requested == 0) {
      requested = 1;
    }
  }
  return std::min(requested, max_workers);
}

jsoncons::json make_batch_row(BatchResult &r) {
  jsoncons::json row = jsoncons::json::object();
  row.insert_or_assign("file", std::move(r.file));
  if (!r.error.empty()) {
    row.insert_or_assign("error", std::move(r.error));
  } else {
    row.insert_or_assign("result", std::move(r.data));
  }
  return row;
}

int write_batch_results(const CliOptions &opts,
                        std::vector<BatchResult> &results) {
  bool any_error = false;
  for (const auto &r : results) {
    if (!r.error.empty()) {
      any_error = true;
      break;
    }
  }

  switch (opts.batch_format) {
  case BatchFormat::Ndjson: {
    for (auto &r : results) {
      xsel::cli::print_json(make_batch_row(r), true);
    }
    break;
  }
  case BatchFormat::JsonArray: {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(results.size());
    for (auto &r : results) {
      arr.push_back(make_batch_row(r));
    }
    xsel::cli::print_json(arr, opts.compact);
    break;
  }
  case BatchFormat::JsonObject: {
    jsoncons::json obj = jsoncons::json::object();
    for (auto &r : results) {
      if (!r.error.empty()) {
        jsoncons::json err_obj = jsoncons::json::object();
        err_obj.insert_or_assign("error", std::move(r.error));
        obj.insert_or_assign(std::move(r.file), std::move(err_obj));
      } else {
        obj.insert_or_assign(std::move(r.file), std::move(r.data));
      }
    }
    xsel::cli::print_json(obj, opts.compact);
    break;
  }
  case BatchFormat::OutDir: {
    fs::create_directories(opts.out_dir);
    for (const auto &r : results) {
      if (!r.error.empty()) {
        std::cerr << "Error [" << r.file << "]: " << r.error << '\n';
        continue;
      }
      const fs::path out_path =
          fs::path(opts.out_dir) /
          (fs::path(r.file).filename().string() + ".json");
      std::ofstream ofs{out_path};
      if (!ofs.is_open()) {
        std::cerr << "Error: Cannot write output file: " << out_path << '\n';
        any_error = true;
        continue;
      }
      xsel::cli::write_json(ofs, r.data, opts.compact);
    }
    break;
  }
  }

  return any_error ? 1 : 0;
}

int run_batch(const CliOptions &opts, const ScraperTemplate &tpl) {
  const size_t n = opts.batch_files.size();
  const size_t num_workers = resolve_worker_count(opts.threads, n);

  if (num_workers > 1) {
    // Initialize DOM parser backend global state once before spawning worker threads.
    lxq::dom::ensureInit();
  }

  std::vector<BatchResult> results(n);
  std::atomic<size_t> next_idx{0};
  scraper::ExtractionMetrics total_metrics;
  scraper::js::JsDebugReport total_js_debug;
  std::mutex metrics_mu;
  const bool want_js_debug = opts.js_debug || !opts.js_trace_file.empty();

  auto worker = [&]() {
    ScraperTemplate local_tpl = tpl;
    scraper::ExtractionMetrics worker_metrics;
    scraper::js::JsDebugReport worker_js_debug;
    while (true) {
      const size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
      if (idx >= n) {
        break;
      }
      const std::string &path = opts.batch_files[idx];
      results[idx].file = path;
      try {
        const std::string html = read_file_strict(path);
        results[idx].data = local_tpl.run(html);
        worker_metrics.add(local_tpl.collect_metrics());
        if (want_js_debug) {
          append_js_debug_report(worker_js_debug,
                                 collect_js_debug_report(local_tpl));
        }
      } catch (const std::exception &e) {
        results[idx].error = e.what();
      }
    }
    std::lock_guard<std::mutex> lock(metrics_mu);
    total_metrics.add(worker_metrics);
    if (want_js_debug) {
      append_js_debug_report(total_js_debug, worker_js_debug);
    }
  };

  if (num_workers == 1) {
    worker();
  } else {
    std::vector<std::thread> pool;
    pool.reserve(num_workers);
    for (size_t t = 0; t < num_workers; ++t) {
      pool.emplace_back(worker);
    }
    for (auto &t : pool) {
      t.join();
    }
  }

  const int rc = write_batch_results(opts, results);
  emit_metrics_if_requested(opts, total_metrics);
  if (want_js_debug) {
    emit_js_debug_report(opts, total_js_debug);
  }
  return rc;
}

#ifdef XSEL_USE_WARC
xsel::warc::WarcFilter build_warc_filter(const CliOptions &opts) {
  xsel::warc::WarcFilter filter;
  filter.warc_types = xsel::warc::parse_csv_filter(opts.warc_types);
  filter.status_ranges = xsel::warc::parse_status_filter(opts.warc_statuses);
  filter.content_types = xsel::warc::parse_csv_filter(opts.warc_content_types);
  filter.url_prefix = opts.warc_url_prefix;
  filter.host = opts.warc_host;
  filter.max_records = opts.warc_max_records;
  filter.strict = opts.strict_warc;
  return filter;
}

jsoncons::json scrape_warc_record(ScraperTemplate &tpl,
                                  const CliOptions &opts,
                                  const xsel::warc::WarcRecord &rec,
                                  bool &had_error) {
  try {
    if (opts.js_url.empty()) {
      tpl.set_js_url(rec.target_uri);
    }
    jsoncons::json data = tpl.run(rec.body);
    return xsel::warc::make_warc_envelope(rec, std::move(data));
  } catch (const std::exception &e) {
    had_error = true;
    return xsel::warc::make_warc_error_envelope(rec, e.what());
  }
}

void set_binary_stdio(std::FILE *stream) {
#ifdef _WIN32
  // Prevent CRLF/Ctrl-Z translation on Windows when streaming binary WARC data.
  _setmode(_fileno(stream), _O_BINARY);
#else
  (void)stream;
#endif
}

std::unique_ptr<xsel::warc::WarcReader>
open_warc_reader(const std::string &path, const xsel::warc::WarcLimits &limits) {
  if (path == "-") {
    set_binary_stdio(stdin);
    return std::make_unique<xsel::warc::WarcReader>(
        std::make_unique<xsel::warc::IstreamByteSource>(std::cin), limits);
  }
  return xsel::warc::WarcReader::from_file(path, limits);
}

void emit_warc_collected_json(const CliOptions &opts,
                              std::vector<jsoncons::json> &collected) {
  if (opts.batch_format == BatchFormat::JsonArray) {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(collected.size());
    for (auto &e : collected) {
      arr.push_back(std::move(e));
    }
    xsel::cli::print_json(arr, opts.compact);
  } else if (opts.batch_format == BatchFormat::JsonObject) {
    jsoncons::json obj = jsoncons::json::object();
    size_t idx = 0;
    for (auto &e : collected) {
      std::string key = e.contains("url") ? e["url"].as<std::string>() : "";
      if (key.empty()) {
        key = "record_" + std::to_string(idx);
      }
      ++idx;
      obj.insert_or_assign(std::move(key), std::move(e));
    }
    xsel::cli::print_json(obj, opts.compact);
  }
}

void report_warc_parse_error(const std::string &path, const std::string &err,
                             bool strict, std::atomic<bool> &any_error) {
  if (err.empty()) {
    return;
  }
  any_error.store(true);
  if (strict) {
    throw std::runtime_error("WARC parse error in '" + path + "': " + err);
  }
  std::cerr << "Warning [" << path << "]: " << err << '\n';
}

int run_warc(const CliOptions &opts, const ScraperTemplate &tpl) {
  const xsel::warc::WarcFilter filter = build_warc_filter(opts);
  xsel::warc::WarcLimits limits;
  limits.max_record_bytes = opts.warc_max_record_bytes;

  const size_t num_workers = resolve_worker_count(opts.threads);

  if (num_workers > 1) {
    lxq::dom::ensureInit();
  }

  const bool stream_ndjson = (opts.batch_format == BatchFormat::Ndjson);
  const bool want_js_debug = opts.js_debug || !opts.js_trace_file.empty();
  if (opts.batch_format == BatchFormat::OutDir) {
    fs::create_directories(opts.out_dir);
  }

  scraper::ExtractionMetrics total_metrics;
  scraper::js::JsDebugReport total_js_debug;
  std::vector<jsoncons::json> collected;
  std::atomic<bool> any_error{false};
  std::atomic<bool> abort_requested{false};
  std::mutex out_mu;
  size_t out_index = 0;

  auto emit_envelope = [&](jsoncons::json env) {
    std::lock_guard<std::mutex> lock(out_mu);
    switch (opts.batch_format) {
    case BatchFormat::Ndjson: {
      std::string line;
      env.dump(line);
      std::cout << line << '\n';
      break;
    }
    case BatchFormat::JsonArray:
    case BatchFormat::JsonObject:
      collected.push_back(std::move(env));
      break;
    case BatchFormat::OutDir: {
      const fs::path out_path =
          fs::path(opts.out_dir) /
          ("record_" + std::to_string(out_index++) + ".json");
      std::ofstream ofs{out_path};
      if (!ofs.is_open()) {
        std::cerr << "Error: Cannot write output file: " << out_path << '\n';
        any_error.store(true);
        return;
      }
      xsel::cli::write_json(ofs, env, opts.compact);
      break;
    }
    }
  };

  if (num_workers <= 1) {
    ScraperTemplate local_tpl = tpl;
    size_t matched_count = 0;
    for (const std::string &path : opts.warc_files) {
      auto reader = open_warc_reader(path, limits);
      xsel::warc::WarcRecord rec;
      std::string err;
      while (reader->next(rec, err)) {
        if (!xsel::warc::matches_warc_filter(rec, filter)) {
          continue;
        }
        bool rec_err = false;
        jsoncons::json env = scrape_warc_record(local_tpl, opts, rec, rec_err);
        if (rec_err) {
          any_error.store(true);
          if (opts.strict_warc) {
            throw std::runtime_error(env["error"].as<std::string>());
          }
        }
        emit_envelope(std::move(env));
        ++matched_count;
        if (filter.max_records > 0 && matched_count >= filter.max_records) {
          break;
        }
      }
      report_warc_parse_error(path, err, opts.strict_warc, any_error);
      if (filter.max_records > 0 && matched_count >= filter.max_records) {
        break;
      }
    }
    total_metrics.add(local_tpl.collect_metrics());
    if (want_js_debug) {
      append_js_debug_report(total_js_debug, collect_js_debug_report(local_tpl));
    }
  } else {
    const size_t queue_cap = num_workers * 4;
    std::deque<xsel::warc::WarcRecord> queue;
    std::mutex queue_mu;
    std::condition_variable cv_not_full;
    std::condition_variable cv_not_empty;
    bool reader_done = false;
    std::string reader_fatal_error;

    auto worker = [&]() {
      ScraperTemplate local_tpl = tpl;
      scraper::ExtractionMetrics worker_metrics;
      scraper::js::JsDebugReport worker_js_debug;
      while (true) {
        xsel::warc::WarcRecord rec;
        {
          std::unique_lock<std::mutex> lock(queue_mu);
          cv_not_empty.wait(lock, [&]() {
            return !queue.empty() || reader_done || abort_requested.load();
          });
          if (abort_requested.load() || (queue.empty() && reader_done)) {
            break;
          }
          rec = std::move(queue.front());
          queue.pop_front();
          cv_not_full.notify_one();
        }
        bool rec_err = false;
        jsoncons::json env = scrape_warc_record(local_tpl, opts, rec, rec_err);
        if (rec_err) {
          any_error.store(true);
          if (opts.strict_warc) {
            abort_requested.store(true);
            cv_not_empty.notify_all();
            cv_not_full.notify_all();
            std::lock_guard<std::mutex> lock(queue_mu);
            if (reader_fatal_error.empty()) {
              reader_fatal_error = env["error"].as<std::string>();
            }
            break;
          }
        }
        emit_envelope(std::move(env));
      }
      worker_metrics.add(local_tpl.collect_metrics());
      if (want_js_debug) {
        append_js_debug_report(worker_js_debug,
                               collect_js_debug_report(local_tpl));
      }
      std::lock_guard<std::mutex> lock(out_mu);
      total_metrics.add(worker_metrics);
      if (want_js_debug) {
        append_js_debug_report(total_js_debug, worker_js_debug);
      }
    };

    std::vector<std::thread> pool;
    pool.reserve(num_workers);
    for (size_t t = 0; t < num_workers; ++t) {
      pool.emplace_back(worker);
    }

    size_t matched_count = 0;
    try {
      for (const std::string &path : opts.warc_files) {
        if (abort_requested.load()) {
          break;
        }
        auto reader = open_warc_reader(path, limits);
        xsel::warc::WarcRecord rec;
        std::string err;
        while (reader->next(rec, err)) {
          if (abort_requested.load()) {
            break;
          }
          if (!xsel::warc::matches_warc_filter(rec, filter)) {
            continue;
          }
          {
            std::unique_lock<std::mutex> lock(queue_mu);
            cv_not_full.wait(lock, [&]() {
              return queue.size() < queue_cap || abort_requested.load();
            });
            if (abort_requested.load()) {
              break;
            }
            queue.push_back(std::move(rec));
            cv_not_empty.notify_one();
          }
          ++matched_count;
          if (filter.max_records > 0 && matched_count >= filter.max_records) {
            break;
          }
        }
        report_warc_parse_error(path, err, opts.strict_warc, any_error);
        if (filter.max_records > 0 && matched_count >= filter.max_records) {
          break;
        }
      }
    } catch (const std::exception &e) {
      abort_requested.store(true);
      std::lock_guard<std::mutex> lock(queue_mu);
      if (reader_fatal_error.empty()) {
        reader_fatal_error = e.what();
      }
    }

    {
      std::lock_guard<std::mutex> lock(queue_mu);
      reader_done = true;
    }
    cv_not_empty.notify_all();
    cv_not_full.notify_all();
    for (auto &t : pool) {
      t.join();
    }
    if (!reader_fatal_error.empty()) {
      throw std::runtime_error(reader_fatal_error);
    }
  }

  if (!stream_ndjson) {
    emit_warc_collected_json(opts, collected);
  }

  emit_metrics_if_requested(opts, total_metrics);
  if (want_js_debug) {
    emit_js_debug_report(opts, total_js_debug);
  }
  return any_error.load() ? 1 : 0;
}

int run_pack_warc(const CliOptions &opts) {
  xsel::warc::WarcWriterOptions wopts;
  wopts.gzip = opts.pack_gzip;
  if (opts.pack_warc_out == "-") {
    set_binary_stdio(stdout);
  }
  std::unique_ptr<xsel::warc::WarcWriter> writer =
      (opts.pack_warc_out == "-")
          ? xsel::warc::WarcWriter::to_stream(std::cout, wopts)
          : xsel::warc::WarcWriter::to_file(opts.pack_warc_out, wopts);

  if (!opts.pack_inputs.empty()) {
    xsel::warc::pack_paths_to_warc(*writer, opts.pack_inputs,
                                   opts.pack_base_url);
  }
  if (!opts.pack_ndjson.empty()) {
    if (opts.pack_ndjson == "-") {
      xsel::warc::pack_ndjson_to_warc(*writer, std::cin);
    } else {
      std::ifstream ifs(opts.pack_ndjson);
      if (!ifs.is_open()) {
        throw std::runtime_error("Cannot open --pack-ndjson file: " +
                                 opts.pack_ndjson);
      }
      xsel::warc::pack_ndjson_to_warc(*writer, ifs);
    }
  }
  writer->close();
  return 0;
}
#endif

#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
int run_eidos_fit_batch(const CliOptions &opts) {
  std::vector<std::string> docs;
  docs.reserve(opts.eidos_fit_files.size());
  for (const auto &path : opts.eidos_fit_files) {
    docs.push_back(read_file_strict(path));
  }

  scraper::EidosFitSpec spec;
  spec.mode = "list";
  spec.model_path = opts.eidos_model_out;
  spec.context.overlay_files = opts.eidos_context_files;

  const std::string rules = scraper::eidos_api::fit_documents(docs, spec);

  auto write_text_file = [](const std::string &path,
                            const std::string &content) {
    const fs::path target(path);
    if (target.has_parent_path() && !target.parent_path().empty()) {
      fs::create_directories(target.parent_path());
    }
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      throw std::runtime_error("Cannot open output file: " + path);
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
  };

  jsoncons::json result = jsoncons::json::object();
  result.insert_or_assign("doc_count", docs.size());
  if (!opts.eidos_model_out.empty()) {
    result.insert_or_assign("model_path", opts.eidos_model_out);
  } else {
    result.insert_or_assign("model", jsoncons::json::parse(rules));
  }
  if (!opts.eidos_export_xsel2.empty()) {
    const std::string xsel_spec = scraper::eidos_api::export_xsel2_spec(rules);
    write_text_file(opts.eidos_export_xsel2, xsel_spec);
    result.insert_or_assign("xsel2_spec_path", opts.eidos_export_xsel2);
  }
  if (!opts.eidos_export_schema.empty()) {
    result.insert_or_assign(
        "schema",
        scraper::eidos_api::export_schema(rules, opts.eidos_export_schema));
  }
  if (!opts.eidos_emit_template.empty()) {
    result.insert_or_assign(
        "template",
        scraper::eidos_api::emit_template(rules, opts.eidos_emit_template));
  }
  if (!opts.eidos_inspect_out.empty()) {
    const std::string overlay =
        scraper::eidos_api::inspect_html(rules, docs.front());
    write_text_file(opts.eidos_inspect_out, overlay);
    result.insert_or_assign("inspect_path", opts.eidos_inspect_out);
  }

  print_json(result, opts.compact);
  return 0;
}
#endif

} // namespace xsel::cli
