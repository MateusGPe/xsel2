#pragma once

#include <jsoncons/json.hpp>
#include <string>
#include <vector>

namespace scraper {

struct SpecStep {
  std::string name;
  jsoncons::json args = jsoncons::json::null();
  std::vector<SpecStep> block;
};

struct SpecExtractor {
  std::string selector;
  std::string key;
  std::vector<SpecStep> steps;
};

struct ScraperSpec {
  int version = 1;
  std::vector<SpecExtractor> extractors;
  std::vector<SpecStep> finalize;

  [[nodiscard]] bool empty() const noexcept {
    return extractors.empty() && finalize.empty();
  }

  void clear() noexcept {
    version = 1;
    extractors.clear();
    finalize.clear();
  }

  void record_extractor(std::string selector, std::string key = "") {
    SpecExtractor ext;
    ext.selector = std::move(selector);
    ext.key = std::move(key);
    extractors.push_back(std::move(ext));
  }

  void record_step(SpecStep step) {
    if (extractors.empty()) {
      extractors.push_back(SpecExtractor{});
    }
    extractors.back().steps.push_back(std::move(step));
  }

  void record_finalize_step(SpecStep step) {
    finalize.push_back(std::move(step));
  }

  void append_spec(const ScraperSpec &other) {
    extractors.insert(extractors.end(), other.extractors.begin(),
                      other.extractors.end());
    finalize.insert(finalize.end(), other.finalize.begin(),
                    other.finalize.end());
  }
};

} // namespace scraper
