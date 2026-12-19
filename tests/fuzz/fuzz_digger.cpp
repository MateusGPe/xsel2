#include "digger/digger.hpp"
#include "fuzz_common.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>

namespace {

constexpr size_t kHeaderBytes = 1u;

#if defined(XSEL_FUZZ_LIBFUZZER)
constexpr std::array<std::string_view, 10> kDiggerTokens = {
    "var state = {a: 1, b: \"hi\", c: true, d: undefined};",
    "window.__INITIAL__ = JSON.parse(\"{\\\"x\\\":123}\");",
    "{foo: 'bar' + 'baz', arr: [1, 2, 3,]}",
    "(((1 + 2)))",
    "{nested: {a: {b: {c: [null, false, 3.14e2]}}}}",
    "\"a\\\"b\" + 'c\\'d'",
    "// line comment\n/* block */\n{k: 0x10}",
    "{unclosed: [1, 2, {x: 3",
    "[[[[[[[[[[1]]]]]]]]]]",
    "JSON.parse('\"double\"')",
};
#endif

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == nullptr || size <= kHeaderBytes ||
      size > xsel::fuzz::kMaxFuzzInputSize) {
    return 0;
  }

  const uint8_t flags = data[0];
  const std::string_view src(reinterpret_cast<const char *>(data + kHeaderBytes),
                             size - kHeaderBytes);

  digger::ParseOptions opts;
  opts.simplify = (flags & 0x01u) != 0u;
  opts.max_tokens = (flags & 0x02u) != 0u ? 128u : 2048u;

  bool ok1 = false;
  std::string out1;
  try {
    jsoncons::json j1;
    digger::ParseDiagnostics diag1;
    digger::parse_object_into(src, j1, opts, &diag1);
    j1.dump(out1);
    ok1 = true;
  } catch (const std::exception &) {
    ok1 = false;
  }

  bool ok2 = false;
  std::string out2;
  try {
    jsoncons::json j2;
    digger::ParseDiagnostics diag2;
    digger::parse_object_into(src, j2, opts, &diag2);
    j2.dump(out2);
    ok2 = true;
  } catch (const std::exception &) {
    ok2 = false;
  }

  if (ok1 != ok2) {
    std::fprintf(
        stderr,
        "XSEL FUZZ DETERMINISM VIOLATION [digger]: success mismatch\n");
    std::abort();
  }
  if (ok1) {
    xsel::fuzz::assert_same_string(out1, out2, "digger.json");
  }
  return 0;
}

#if defined(XSEL_FUZZ_LIBFUZZER)
extern "C" size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size,
                                          size_t max_size, unsigned int seed) {
  return xsel::fuzz::custom_mutate_delimited(
      data, size, max_size, seed, kHeaderBytes, '\n', 4u, kDiggerTokens,
      kDiggerTokens);
}
#endif
