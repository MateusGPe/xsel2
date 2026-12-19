#include "fuzz_common.hpp"
#include "query/json_query.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr size_t kHeaderBytes = 2u;

#if defined(XSEL_FUZZ_LIBFUZZER)
constexpr std::array<std::string_view, 8> kJsonTokens = {
    "{\"a\":1,\"b\":[true,false,null,\"hi\"]}",
    "[{\"name\":\"x\",\"price\":9.99},{\"name\":\"y\",\"price\":19.5}]",
    "{\"nested\":{\"deep\":{\"val\":42}}}",
    "a,b,c\n1,\"two,2\",3\n4,5,6\n",
    "{\"type\":\"object\",\"properties\":{\"a\":{\"type\":\"number\"}}}",
    "{\"a\": /* comment */ 1,}",
    "[1,2,3,4,5]",
    "null",
};

constexpr std::array<std::string_view, 8> kQueryTokens = {
    "b[0]",
    "items[*].name",
    "length(@)",
    "$.nested.deep.val",
    "$[*].price",
    "$..*",
    "{\"type\":\"array\"}",
    "sort_by(@, &price)",
};
#endif

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == nullptr || size <= kHeaderBytes ||
      size > xsel::fuzz::kMaxFuzzInputSize) {
    return 0;
  }

  const uint8_t mode = data[0];
  const uint8_t opts_byte = data[1];
  std::string_view cursor(reinterpret_cast<const char *>(data + kHeaderBytes),
                          size - kHeaderBytes);
  std::string_view part1 = xsel::fuzz::consume_delimited(cursor, '\0');
  std::string_view part2 = cursor;

  xsel::query::JsonParseOptions parse_opts;
  parse_opts.allow_comments = (opts_byte & 0x01u) != 0u;
  parse_opts.allow_trailing_comma = (opts_byte & 0x02u) != 0u;
  parse_opts.allow_inf_and_nan = (opts_byte & 0x04u) != 0u;
  parse_opts.lossless_number = (opts_byte & 0x08u) != 0u;
  parse_opts.max_nesting_depth = 16 + static_cast<int>((opts_byte >> 4) * 8);

  try {
    switch (mode % 5u) {
    case 0: { // parse + dump round-trip
      auto doc = xsel::query::parse_json(part1, parse_opts);
      const bool pretty = (opts_byte & 0x10u) != 0u;
      std::string dumped = xsel::query::dump_json(doc, pretty, 2);
      auto reparsed = xsel::query::parse_json(dumped, parse_opts);
      (void)reparsed;
      break;
    }
    case 1: { // JMESPath
      auto doc = xsel::query::parse_json(part1, parse_opts);
      auto res = xsel::query::evaluate_jmespath(doc, part2);
      (void)xsel::query::dump_json(res, false);
      break;
    }
    case 2: { // JSONPath
      auto doc = xsel::query::parse_json(part1, parse_opts);
      auto res = xsel::query::evaluate_jsonpath(doc, part2);
      (void)xsel::query::dump_json(res, false);
      break;
    }
    case 3: { // JSON Schema validation
      auto doc = xsel::query::parse_json(part1, parse_opts);
      auto schema = xsel::query::parse_json(part2, parse_opts);
      std::vector<std::string> errors;
      (void)xsel::query::validate_json_schema(doc, schema, &errors);
      break;
    }
    case 4: { // CSV decode + encode
      xsel::query::CsvOptions csv_opts;
      csv_opts.assume_header = (opts_byte & 0x01u) != 0u;
      csv_opts.trim = (opts_byte & 0x02u) != 0u;
      csv_opts.delimiter = (opts_byte & 0x04u) != 0u ? ';' : ',';
      auto doc = xsel::query::decode_csv(part1, csv_opts);
      std::string encoded = xsel::query::encode_csv(doc, csv_opts);
      (void)encoded;
      break;
    }
    }
  } catch (const std::exception &) {
    // Expected parse/query/schema errors are fine.
  }
  return 0;
}

#if defined(XSEL_FUZZ_LIBFUZZER)
extern "C" size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size,
                                          size_t max_size, unsigned int seed) {
  return xsel::fuzz::custom_mutate_delimited(
      data, size, max_size, seed, kHeaderBytes, '\0', 2u, kJsonTokens,
      kQueryTokens);
}
#endif
