#include "fuzz_common.hpp"
#include "scraper/spec/yaml_codec.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace {

#if defined(XSEL_FUZZ_LIBFUZZER)
constexpr std::array<std::string_view, 16> kYamlSpecTokens = {
    "version: 1\n",
    "vars:\n  sel: h1\n",
    "scrapers:\n  main:\n",
    "fields:\n  title: h1.title\n",
    "extractors:\n  - select: .card\n    steps:\n",
    "      - text\n",
    "      - squish\n",
    "      - set: title\n",
    "      - attr: href\n",
    "      - regex_extract: [\"([0-9]+)\", 1]\n",
    "      - when_exists:\n          selector: .tag\n          steps: [text]\n",
    "      - unless_exists:\n          selector: .oos\n          steps: [trim]\n",
    "      - tee: [lower, { set: low }]\n",
    "finalize:\n  - pick_keys: [title]\n",
    "  - jmespath: \"{title: title}\"\n",
    "  - $var: keep\n",
};
#endif

std::string sorted_keys(
    const absl::flat_hash_map<std::string, scraper::ScraperBuilder> &map) {
  std::vector<std::string> keys;
  keys.reserve(map.size());
  for (const auto &kv : map) {
    keys.push_back(kv.first);
  }
  std::sort(keys.begin(), keys.end());
  std::string out;
  for (const auto &k : keys) {
    out.append(k);
    out.push_back('\n');
  }
  return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == nullptr || size == 0 || size > xsel::fuzz::kMaxFuzzInputSize) {
    return 0;
  }

  const std::string src(reinterpret_cast<const char *>(data), size);

  bool ok1 = false;
  std::string keys1;
  std::string dumped1;
  try {
    auto scrapers = scraper::spec::parse_scrapers_yaml(src);
    keys1 = sorted_keys(scrapers);
    dumped1 = scraper::spec::dump_scrapers_yaml(scrapers);
    ok1 = true;
  } catch (const std::exception &) {
    ok1 = false;
  }

  bool ok2 = false;
  std::string keys2;
  std::string dumped2;
  try {
    auto scrapers = scraper::spec::parse_scrapers_yaml(src);
    keys2 = sorted_keys(scrapers);
    dumped2 = scraper::spec::dump_scrapers_yaml(scrapers);
    ok2 = true;
  } catch (const std::exception &) {
    ok2 = false;
  }

  if (ok1 != ok2) {
    std::fprintf(
        stderr,
        "XSEL FUZZ DETERMINISM VIOLATION [spec_yaml]: success mismatch\n");
    std::abort();
  }
  if (ok1) {
    xsel::fuzz::assert_same_string(keys1, keys2, "spec_yaml.keys");
    xsel::fuzz::assert_same_string(dumped1, dumped2, "spec_yaml.dumped");
    // Round-trip re-parse must not crash or throw UB/assert.
    try {
      (void)scraper::spec::parse_scrapers_yaml(dumped1);
    } catch (const std::exception &) {
    }
  }
  return 0;
}

#if defined(XSEL_FUZZ_LIBFUZZER)
extern "C" size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size,
                                          size_t max_size, unsigned int seed) {
  return xsel::fuzz::custom_mutate_delimited(
      data, size, max_size, seed, 0u, '\n', 8u, kYamlSpecTokens,
      kYamlSpecTokens);
}
#endif
