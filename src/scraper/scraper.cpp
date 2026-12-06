#include "scraper/scraper.hpp"
#include "scraper/merge.hpp"
#include <iostream>
#include <stdexcept>

namespace scraper {

namespace {

std::vector<std::shared_ptr<Extractor>>
clone_extractors(const std::vector<std::shared_ptr<Extractor>> &src) {
  std::vector<std::shared_ptr<Extractor>> out;
  out.reserve(src.size());
  for (const auto &ext : src) {
    out.push_back(ext ? std::make_shared<Extractor>(*ext) : nullptr);
  }
  return out;
}

} // namespace

Scraper::Scraper(const Scraper &other)
    : extractors_(clone_extractors(other.extractors_)),
      finalize_steps_(other.finalize_steps_), error_policy_(other.error_policy_),
      errors_(other.errors_), in_block_(other.in_block_),
      last_metrics_(other.last_metrics_), strict_js_(other.strict_js_),
      max_scan_bytes_(other.max_scan_bytes_),
      max_digger_tokens_(other.max_digger_tokens_),
      js_config_(other.js_config_) {}

Scraper &Scraper::operator=(const Scraper &other) {
  if (this != &other) {
    extractors_ = clone_extractors(other.extractors_);
    finalize_steps_ = other.finalize_steps_;
    error_policy_ = other.error_policy_;
    errors_ = other.errors_;
    in_block_ = other.in_block_;
    last_metrics_ = other.last_metrics_;
    strict_js_ = other.strict_js_;
    max_scan_bytes_ = other.max_scan_bytes_;
    max_digger_tokens_ = other.max_digger_tokens_;
    js_config_ = other.js_config_;
  }
  return *this;
}

void Scraper::add_step(std::shared_ptr<Step> step) {
  if (extractors_.empty()) {
    extractors_.push_back(std::make_shared<Extractor>(nullptr, ""));
  }
  extractors_.back()->append_step(std::move(step));
}

void Scraper::add_dict_step(std::shared_ptr<Step> step) {
  if (!step) {
    return;
  }
  if (in_block_) {
    add_step(std::move(step));
  } else {
    finalize_steps_.push_back(std::move(step));
  }
}

void Scraper::scrape_document(Document &document, jsoncons::json &data,
                              std::string_view error_prefix,
                              std::ostream &error_stream) {
  ExtractionOptions opts{error_policy_, &errors_, nullptr, &last_metrics_,
                         strict_js_, max_scan_bytes_, max_digger_tokens_};
  scrape_document(document, data, error_prefix, error_stream, opts);
}

void Scraper::scrape_document(Document &document, jsoncons::json &data,
                              std::string_view error_prefix,
                              std::ostream &error_stream,
                              const ExtractionOptions &opts) {
  QueryResult root(document.getNativeRoot());
  perform_extraction(root, data, error_prefix, error_stream, opts);
}

void Scraper::perform_extraction(QueryResult &selection, jsoncons::json &data,
                                 std::string_view error_prefix,
                                 std::ostream &error_stream) {
  ExtractionOptions opts{error_policy_, &errors_, nullptr, &last_metrics_,
                         strict_js_, max_scan_bytes_, max_digger_tokens_};
  perform_extraction(selection, data, error_prefix, error_stream, opts);
}

void Scraper::perform_extraction(QueryResult &selection, jsoncons::json &data,
                                 std::string_view error_prefix,
                                 std::ostream &error_stream,
                                 const ExtractionOptions &opts) {
  if (opts.errors == &errors_) {
    errors_.clear();
  }
  if (opts.metrics == nullptr || opts.metrics == &last_metrics_) {
    last_metrics_.reset();
  }
  bool aborted = false;
  ExtractionOptions local_opts = opts;
  local_opts.aborted = &aborted;
  if (local_opts.metrics == nullptr) {
    local_opts.metrics = &last_metrics_;
  }
  if (!local_opts.strict_js) {
    local_opts.strict_js = strict_js_;
  }
  if (local_opts.max_scan_bytes == 0) {
    local_opts.max_scan_bytes = max_scan_bytes_;
  }
  if (local_opts.max_digger_tokens == 0) {
    local_opts.max_digger_tokens = max_digger_tokens_;
  }
  local_opts.js_config = js_config_;
  local_opts.js_mocks = &js_mocks_;
  local_opts.js_spies = &js_spies_;
  std::shared_ptr<js::JsSession> doc_js_session;
  if (local_opts.js_session == nullptr) {
    local_opts.js_session = &doc_js_session;
  }
  for (auto &ext : extractors_) {
    ext->extract(selection, data, error_prefix, error_stream, local_opts);
    if (aborted) {
      break;
    }
  }
  preprocess_key_value(data);

  if (!finalize_steps_.empty()) {
    Node root_node = selection.front().value_or(Node(nullptr));
    ExecutionContext ctx = local_opts.make_context();
    std::vector<std::string> empty_vals;
    for (const auto &step : finalize_steps_) {
      if (!step) {
        continue;
      }
      try {
        step->apply(root_node, empty_vals, data, ctx);
      } catch (const std::exception &e) {
        handle_step_error(e, error_prefix, "finalize", error_stream,
                          local_opts);
        empty_vals.clear();
      }
      if (ctx.abort_scraper) {
        break;
      }
    }
    preprocess_key_value(data);
  }

  if (doc_js_session != nullptr) {
    if (local_opts.metrics != nullptr) {
      local_opts.metrics->js_dom_mutations +=
          doc_js_session->dom_mutation_count();
    }
    last_js_debug_report_ = doc_js_session->debug_report();
  } else {
    last_js_debug_report_ = js::JsDebugReport{};
  }
}

jsoncons::json Scraper::scrape_from_string(std::string_view content) {
  Document doc;
  doc.parseMemory(content);
  jsoncons::json result = jsoncons::json::object();
  scrape_document(doc, result, "string_content");
  return result;
}

jsoncons::json Scraper::scrape_from_file(std::string_view filename) {
  Document doc;
  if (!doc.parse(filename)) {
    std::cerr << "[xsel2] Warning: Failed to open or parse file: " << filename
              << '\n';
    return jsoncons::json::object();
  }
  jsoncons::json result = jsoncons::json::object();
  scrape_document(doc, result, filename);
  return result;
}

} // namespace scraper
