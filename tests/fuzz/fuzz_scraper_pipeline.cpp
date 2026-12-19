#include "fuzz_common.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <sstream>
#include <string>
#include <string_view>

namespace {

constexpr size_t kHeaderBytes = 2u;

#if defined(XSEL_FUZZ_LIBFUZZER)
constexpr std::array<std::string_view, 10> kDslTokens = {
    "Main := Scraper().find(\"h1\", Value.Text).set(\"title\");",
    "Main := Scraper().find(\"li\", Value.Text).set(\"items\");",
    "Main := Scraper().find(\"a\", Value.Attr(\"href\")).set(\"link\");",
    "Main := Scraper().select(\"div.card\", \"cards\").(.find(\".title\", Value.Text).trim().set(\"title\"));",
    "Main := Scraper().find(\"meta\", Value.Attr(\"content\")).set(\"meta\");",
    "Main := Scraper().find(\"script\", Value.Text).set(\"script\");",
    "Main := Scraper().find(\"div\", Value.Text).trim().lower().set(\"t\");",
    "Main := Scraper().find(\"span\", Value.Text).to_int().set(\"n\");",
    "Main := Scraper().find(\"p\", Value.Text).regex(\"([0-9]+)\").set(\"p\");",
    "Main := Scraper().find(\"a\", Value.Attr(\"href\")).url_join(\"https://example.com\").set(\"u\");",
};

constexpr std::array<std::string_view, 10> kHtmlTokens = {
    "<html><body><h1>Title</h1><p>Price 42</p></body></html>",
    "<ul><li>One</li><li>Two</li><li>Three</li></ul>",
    "<div class=\"card\"><a href=\"/p/1\">Link</a><span>123</span></div>",
    "<table><tr><td>A</td><td>1</td></tr><tr><td>B</td><td>2</td></tr></table>",
    "<head><meta name=\"desc\" content=\"hello\"></head><body></body>",
    "<script>var data = {a: 1, b: \"two\"};</script>",
    "<div><div><div><div><div>deep</div></div></div></div></div>",
    "<div>unclosed<span>text",
    "<!-- comment --><![CDATA[raw]]>",
    "<svg><path d=\"M0 0\"/></svg>",
};
#endif

void configure_scraper(scraper::Scraper &s, uint8_t flags, uint8_t limit_byte) {
  switch (flags % 3u) {
  case 0:
    s.set_error_policy(scraper::ErrorPolicy::LogAndContinue);
    break;
  case 1:
    s.set_error_policy(scraper::ErrorPolicy::CollectErrors);
    break;
  case 2:
    s.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    break;
  }
  const uint32_t scan_lim =
      xsel::fuzz::pick_boundary_u32(limit_byte, 64u * 1024u);
  s.set_max_scan_bytes(scan_lim == 0u ? 0u : static_cast<size_t>(scan_lim));
  s.set_max_digger_tokens(
      limit_byte & 0x80u ? 256u : 4096u);
  s.set_js_memory_limit(1024u * 1024u);
  s.set_js_max_stack(256u * 1024u);
}

std::string run_once(const std::string &dsl_src, std::string_view html,
                     uint8_t flags, uint8_t limit_byte, bool &ok) {
  ok = false;
  try {
    scraper::dsl::DslParser parser;
    auto builders = parser.parse(dsl_src);
    if (builders.empty()) {
      return {};
    }
    auto it = builders.find("Main");
    if (it == builders.end()) {
      // Pick the lexicographically smallest scraper name so repeated runs
      // over absl::flat_hash_map stay deterministic.
      it = builders.begin();
      for (auto cur = std::next(it); cur != builders.end(); ++cur) {
        if (cur->first < it->first) {
          it = cur;
        }
      }
    }
    auto sc = it->second;
    configure_scraper(sc, flags, limit_byte);
    jsoncons::json out = sc.scrape_from_string(html);
    std::string dumped;
    out.dump(dumped);
    ok = true;
    return dumped;
  } catch (const std::exception &) {
    return {};
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == nullptr || size <= kHeaderBytes ||
      size > xsel::fuzz::kMaxFuzzInputSize) {
    return 0;
  }

  const uint8_t flags = data[0];
  const uint8_t limit_byte = data[1];
  std::string_view cursor(reinterpret_cast<const char *>(data + kHeaderBytes),
                          size - kHeaderBytes);

  std::string_view dsl_view = xsel::fuzz::consume_delimited(cursor, '\0');
  std::string_view html_view = cursor;

  // Keep default DSL when the first segment is empty so HTML-only mutations
  // still exercise the full scraping engine.
  const std::string dsl_src =
      dsl_view.empty()
          ? std::string(
                "Main := Scraper()"
                ".find(\"h1,h2\", Value.Text).trim().set(\"h\")"
                ".find(\"a\", Value.Attr(\"href\")).set(\"links\");")
          : std::string(dsl_view);

  bool ok1 = false;
  std::string out1 = run_once(dsl_src, html_view, flags, limit_byte, ok1);
  if ((flags & 0x04u) != 0u) {
    bool ok2 = false;
    std::string out2 = run_once(dsl_src, html_view, flags, limit_byte, ok2);
    if (ok1 != ok2) {
      std::fprintf(
          stderr,
          "XSEL FUZZ DETERMINISM VIOLATION [scraper_pipeline]: ok mismatch\n");
      std::abort();
    }
    if (ok1) {
      xsel::fuzz::assert_same_string(out1, out2, "scraper_pipeline.json");
    }
  }
  return 0;
}

#if defined(XSEL_FUZZ_LIBFUZZER)
extern "C" size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size,
                                          size_t max_size, unsigned int seed) {
  return xsel::fuzz::custom_mutate_delimited(
      data, size, max_size, seed, kHeaderBytes, '\0', 2u, kDslTokens,
      kHtmlTokens);
}

extern "C" size_t LLVMFuzzerCustomCrossOver(const uint8_t *data1, size_t size1,
                                            const uint8_t *data2, size_t size2,
                                            uint8_t *out, size_t max_out_size,
                                            unsigned int seed) {
  return xsel::fuzz::custom_crossover_delimited(
      data1, size1, data2, size2, out, max_out_size, seed, kHeaderBytes, '\0',
      2u);
}
#endif
