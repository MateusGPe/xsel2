#include "fuzz_common.hpp"
#include "scraper/js/js_session.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <lxml2-query.h>
#include <string>
#include <string_view>

namespace {

constexpr size_t kHeaderBytes = 1u;

#if defined(XSEL_FUZZ_LIBFUZZER)
constexpr std::array<std::string_view, 8> kHtmlTokens = {
    "<html><body><div id=\"app\">Hello</div></body></html>",
    "<ul><li class=\"item\">A</li><li class=\"item\">B</li></ul>",
    "<p data-x=\"1\">Text</p>",
    "<a href=\"/next\">Next</a>",
    "<div><span>Nested</span></div>",
    "<div>unclosed",
    "",
    "<script>window.__X__ = 42;</script>",
};

constexpr std::array<std::string_view, 8> kJsTokens = {
    "document.querySelector('#app').textContent",
    "document.querySelectorAll('.item').length",
    "var el = document.createElement('span'); el.textContent = 'ok'; document.body.appendChild(el);",
    "JSON.stringify({a: 1, b: [2, 3]})",
    "localStorage.setItem('k', 'v'); localStorage.getItem('k')",
    "window.location.href",
    "while(true){}",
    "throw new Error('boom')",
};
#endif

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == nullptr || size <= kHeaderBytes ||
      size > xsel::fuzz::kMaxFuzzInputSize) {
    return 0;
  }

  const uint8_t flags = data[0];
  std::string_view cursor(reinterpret_cast<const char *>(data + kHeaderBytes),
                          size - kHeaderBytes);
  std::string_view html = xsel::fuzz::consume_delimited(cursor, '\0');
  std::string_view code = cursor;

  if (code.empty()) {
    return 0;
  }

  try {
    Document doc;
    if (!doc.parseMemory(
            std::string(html.empty() ? "<html><body></body></html>" : html))) {
      return 0;
    }

    scraper::js::JsConfig cfg;
    cfg.enable_browser_shims = (flags & 0x01u) != 0u;
    cfg.limits.memory_limit_bytes = 2u * 1024u * 1024u;
    cfg.limits.max_stack_bytes = 256u * 1024u;
    cfg.limits.timeout_ms = 50u;

    auto session = scraper::js::make_js_session(doc.getNativeDoc(), cfg);
    auto res = session->eval(code);
    (void)res;
    if ((flags & 0x02u) != 0u) {
      session->flush_events();
    }
    (void)session->dom_mutation_count();
  } catch (const std::exception &) {
    // Expected JS syntax/runtime/timeout/OOM errors are fine.
  }
  return 0;
}

#if defined(XSEL_FUZZ_LIBFUZZER)
extern "C" size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size,
                                          size_t max_size, unsigned int seed) {
  return xsel::fuzz::custom_mutate_delimited(
      data, size, max_size, seed, kHeaderBytes, '\0', 2u, kHtmlTokens,
      kJsTokens);
}
#endif
