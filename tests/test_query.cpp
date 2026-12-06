#include "query/json_query.hpp"
#include <catch2/catch_test_macros.hpp>

TEST_CASE("json_query evaluates JMESPath expressions", "[query]") {
  const auto doc = jsoncons::json::parse(R"({
    "inventory": [
      {"id": "A1", "name": "Desk Lamp", "price": 24.99, "available": true},
      {"id": "A2", "name": "Office Chair", "price": 149.00, "available": false},
      {"id": "A3", "name": "USB Cable", "price": 8.50, "available": true}
    ]
  })");

  const auto res = xsel::query::evaluate_jmespath(
      doc, "inventory[?available && price < `50`].{id: id, name: name}");
  REQUIRE(res.is_array());
  REQUIRE(res.size() == 2);
  CHECK(res[0]["id"].as<std::string>() == "A1");
  CHECK(res[1]["name"].as<std::string>() == "USB Cable");
}

TEST_CASE("json_query evaluates JSONPath expressions", "[query]") {
  const auto doc = jsoncons::json::parse(R"({
    "store": {
      "books": [
        {"title": "Book A", "price": 10},
        {"title": "Book B", "price": 25}
      ]
    }
  })");

  const auto res =
      xsel::query::evaluate_jsonpath(doc, "$.store.books[?(@.price > 15)].title");
  REQUIRE(res.is_array());
  REQUIRE(res.size() == 1);
  CHECK(res[0].as<std::string>() == "Book B");
}

TEST_CASE("json_query throws runtime_error on invalid expressions", "[query]") {
  const auto doc = jsoncons::json::parse(R"({"a": 1})");
  CHECK_THROWS_AS(xsel::query::evaluate_jmespath(doc, "a[?"),
                  std::runtime_error);
  CHECK_THROWS_AS(xsel::query::evaluate_jsonpath(doc, "$[invalid"),
                  std::runtime_error);
}

TEST_CASE("json_query evaluate dispatches dialects and handles missing paths",
          "[query]") {
  const auto doc = jsoncons::json::parse(R"({"user": {"name": "Ada"}})");

  const auto jmes = xsel::query::evaluate(
      xsel::query::QueryDialect::JmesPath, doc, "user.name");
  CHECK(jmes.as<std::string>() == "Ada");

  const auto jmes_missing = xsel::query::evaluate(
      xsel::query::QueryDialect::JmesPath, doc, "user.missing");
  CHECK(jmes_missing.is_null());

  const auto jp = xsel::query::evaluate(
      xsel::query::QueryDialect::JsonPath, doc, "$.user.name");
  REQUIRE(jp.is_array());
  REQUIRE(jp.size() == 1);
  CHECK(jp[0].as<std::string>() == "Ada");

  const auto jp_empty = xsel::query::evaluate(
      xsel::query::QueryDialect::JsonPath, jsoncons::json::object(), "$.a");
  REQUIRE(jp_empty.is_array());
  CHECK(jp_empty.empty());
}


TEST_CASE("json_query parse_json and dump_json handle options", "[query]") {
  const std::string raw = R"({
    // line comment
    "a": 1, /* block comment */
    "b": [1, 2,],
    "c": 123.45678901234567890123456789
  })";

  CHECK_THROWS_AS(xsel::query::parse_json(raw), std::runtime_error);

  xsel::query::JsonParseOptions opts;
  opts.allow_comments = true;
  opts.allow_trailing_comma = true;
  opts.lossless_number = true;
  const auto doc = xsel::query::parse_json(raw, opts);
  CHECK(doc["a"].as<int>() == 1);
  REQUIRE(doc["b"].is_array());
  CHECK(doc["b"].size() == 2);
  CHECK(doc["c"].as<std::string>() == "123.45678901234567890123456789");

  const std::string compact = xsel::query::dump_json(doc, false);
  CHECK(compact.find('\n') == std::string::npos);
  const std::string pretty = xsel::query::dump_json(doc, true, 2);
  CHECK(pretty.find('\n') != std::string::npos);
}

TEST_CASE("json_query supports jsonschema validation", "[query]") {
  const auto schema = jsoncons::json::parse(R"({
    "type": "object",
    "required": ["title", "price"],
    "properties": {
      "title": {"type": "string"},
      "price": {"type": "number", "minimum": 0}
    }
  })");

  const auto valid_doc = jsoncons::json::parse(R"({"title": "Lamp", "price": 12.5})");
  std::vector<std::string> errors;
  CHECK(xsel::query::validate_json_schema(valid_doc, schema, &errors));
  CHECK(errors.empty());

  const auto bad_doc = jsoncons::json::parse(R"({"title": "Lamp", "price": -5})");
  CHECK_FALSE(xsel::query::validate_json_schema(bad_doc, schema, &errors));
  CHECK_FALSE(errors.empty());
}

TEST_CASE("json_query supports CSV encode and decode", "[query]") {
  const std::string csv_in = "name,score\nAda,10\nBob,20\n";
  const auto csv_json = xsel::query::decode_csv(csv_in);
  REQUIRE(csv_json.is_array());
  REQUIRE(csv_json.size() == 2);
  CHECK(csv_json[0]["name"].as<std::string>() == "Ada");
  CHECK(csv_json[1]["score"].as<int>() == 20);

  const std::string csv_out = xsel::query::encode_csv(csv_json);
  CHECK(csv_out.find("Ada,10") != std::string::npos);
}

TEST_CASE("json_query handles nesting depth, trailing commas, and comments",
          "[query][edge]") {
  // Unterminated block comment with allow_comments=true should not hang/crash
  xsel::query::JsonParseOptions opts;
  opts.allow_comments = true;
  const auto parsed =
      xsel::query::parse_json(R"({"a": 1} /* unterminated)", opts);
  CHECK(parsed["a"].as<int>() == 1);

  // Nesting depth enforcement
  xsel::query::JsonParseOptions depth_opts;
  depth_opts.max_nesting_depth = 2;
  CHECK_THROWS_AS(xsel::query::parse_json("[[[1]]]", depth_opts),
                  std::runtime_error);

  // Trailing comma & Inf/NaN options
  xsel::query::JsonParseOptions relaxed;
  relaxed.allow_trailing_comma = true;
  const auto tc = xsel::query::parse_json(R"({"a": [1, 2,],})", relaxed);
  CHECK(tc["a"].size() == 2);

  // dump_json indent clamping
  const auto doc = jsoncons::json::parse(R"({"a": 1})");
  const auto indent_neg = xsel::query::dump_json(doc, true, -5);
  CHECK(indent_neg.find("\n\"a\"") != std::string::npos);
  const auto indent_max = xsel::query::dump_json(doc, true, 100);
  CHECK(indent_max.find("\n                \"a\"") != std::string::npos);
}

TEST_CASE("json_query rejects malformed JMESPath expressions", "[query][edge]") {
  const auto doc = jsoncons::json::parse(R"({"a": {"b": [1, 2, 3]}})");
  for (const char *expr : {"a.", "a[?", "a.{", "a[", "[?@ ==", "a..b", "@@@"}) {
    INFO("expr=" << expr);
    CHECK_THROWS_AS(xsel::query::evaluate_jmespath(doc, expr), std::runtime_error);
  }
  // A well-formed expression with unknown function is a runtime error too.
  CHECK_THROWS_AS(xsel::query::evaluate_jmespath(doc, "no_such_fn(a)"),
                  std::runtime_error);
}

TEST_CASE("json_query rejects malformed JSONPath expressions", "[query][edge]") {
  const auto doc = jsoncons::json::parse(R"({"a": [1, 2, 3]})");
  for (const char *expr : {"$[", "$.a[?(@ >)]", "$..[", "$.a[1:2:3:4]"}) {
    INFO("expr=" << expr);
    CHECK_THROWS_AS(xsel::query::evaluate_jsonpath(doc, expr), std::runtime_error);
  }
}

TEST_CASE("json_query JSONPath/JMESPath on non-container documents", "[query][edge]") {
  const jsoncons::json scalar(42);
  const auto jp = xsel::query::evaluate_jsonpath(scalar, "$.a");
  REQUIRE(jp.is_array());
  CHECK(jp.empty());
  const auto jm = xsel::query::evaluate_jmespath(scalar, "a");
  CHECK(jm.is_null());
  const auto jm_len = xsel::query::evaluate_jmespath(jsoncons::json::array(), "length(@)");
  CHECK(jm_len.as<int>() == 0);
}

TEST_CASE("json_query parse_json rejects malformed input and honours depth limit",
          "[query][edge]") {
  for (const char *bad : {"", "{", "[1,", R"({"a":})", R"({"a" 1})", "nul", "\"unterminated"}) {
    INFO("input=" << bad);
    CHECK_THROWS_AS(xsel::query::parse_json(bad), std::runtime_error);
  }
  // NaN/Infinity only with allow_inf_and_nan.
  CHECK_THROWS_AS(xsel::query::parse_json("[NaN]"), std::runtime_error);

  xsel::query::JsonParseOptions shallow;
  shallow.max_nesting_depth = 4;
  CHECK_NOTHROW((void)xsel::query::parse_json("[[1]]", shallow));
  CHECK_THROWS_AS(xsel::query::parse_json("[[[[[[1]]]]]]", shallow),
                  std::runtime_error);
}

TEST_CASE("json_query schema validation reports each violation and rejects bad schemas",
          "[query][edge]") {
  const auto schema = jsoncons::json::parse(R"({
    "type": "object",
    "required": ["a", "b"],
    "properties": {"a": {"type": "integer"}, "b": {"type": "string", "minLength": 3}}
  })");
  const auto doc = jsoncons::json::parse(R"({"a": "x", "b": "z"})");
  std::vector<std::string> errors;
  CHECK_FALSE(xsel::query::validate_json_schema(doc, schema, &errors));
  CHECK(errors.size() >= 2);

  // null errors_out pointer is allowed
  CHECK_FALSE(xsel::query::validate_json_schema(doc, schema, nullptr));

  // Missing required key
  errors.clear();
  CHECK_FALSE(xsel::query::validate_json_schema(jsoncons::json::object(), schema, &errors));
  CHECK_FALSE(errors.empty());

  const auto bad_schema = jsoncons::json::parse(R"({"type": 123})");
  CHECK_THROWS_AS(xsel::query::validate_json_schema(doc, bad_schema, &errors),
                  std::runtime_error);
}

TEST_CASE("json_query CSV edge cases: quoting, ragged rows, delimiters, empty input",
          "[query][edge]") {
  const auto quoted = xsel::query::decode_csv("a,b\n\"x,1\",\"he said \"\"hi\"\"\"\n");
  REQUIRE(quoted.is_array());
  REQUIRE(quoted.size() == 1);
  CHECK(quoted[0]["a"].as<std::string>() == "x,1");
  CHECK(quoted[0]["b"].as<std::string>() == "he said \"hi\"");

  CHECK_THROWS_AS(xsel::query::decode_csv(""), std::runtime_error);

  xsel::query::CsvOptions semi;
  semi.delimiter = ';';
  const auto semi_doc = xsel::query::decode_csv("a;b\n1;2\n", semi);
  REQUIRE(semi_doc.size() == 1);
  CHECK(semi_doc[0]["b"].as<int>() == 2);

  xsel::query::CsvOptions no_header;
  no_header.assume_header = false;
  const auto rows = xsel::query::decode_csv("1,2\n3,4\n", no_header);
  REQUIRE(rows.is_array());
  CHECK(rows.size() == 2);
  CHECK(rows[1][1].as<int>() == 4);

  // Round trip preserves embedded commas, quotes, and newlines
  const auto original = jsoncons::json::parse(
      R"([{"k": "a,b", "v": "q\"uote"}, {"k": "plain", "v": "x"}])");
  const auto encoded = xsel::query::encode_csv(original);
  CHECK(encoded.find("\"a,b\",\"q\"\"uote\"") != std::string::npos);
  const auto decoded = xsel::query::decode_csv(encoded);
  REQUIRE(decoded.is_array());
  REQUIRE(decoded.size() == 2);
  CHECK(decoded[0]["k"].as<std::string>() == "a,b");
  CHECK(decoded[0]["v"].as<std::string>() == "q\"uote");
  CHECK(decoded[1]["k"].as<std::string>() == "plain");

  // Ragged rows: missing cells are omitted, extra cells get positional names.
  const auto ragged = xsel::query::decode_csv("a,b\n1\n2,3\n");
  CHECK(ragged == jsoncons::json::parse(R"([{"a":1},{"a":2,"b":3}])"));

  // Unterminated quoted field is rejected with runtime_error.
  CHECK_THROWS_AS(xsel::query::decode_csv("a,b\n\"open,1\n"), std::runtime_error);
}

TEST_CASE("json_query CSV round-trips fields containing newlines",
          "[query][edge]") {
  const auto original = jsoncons::json::parse(R"([{"k": "line\nbreak", "v": "plain"}])");
  const auto decoded = xsel::query::decode_csv(xsel::query::encode_csv(original));
  REQUIRE(decoded.is_array());
  CHECK(decoded == original);
}

TEST_CASE("json_query allow_inf_and_nan, validate_schema_keywords, CSV options, and evaluate dialect",
          "[query][edge]") {
  // allow_inf_and_nan = true converts "NaN"/"Inf"/"-Inf" strings to IEEE doubles
  xsel::query::JsonParseOptions inf_opts;
  inf_opts.allow_inf_and_nan = true;
  const auto inf_doc =
      xsel::query::parse_json(R"({"a": "NaN", "b": "Inf", "c": "-Inf"})", inf_opts);
  CHECK(inf_doc["a"].is_string());
  CHECK(inf_doc["a"].as<std::string>() == "NaN");

  // validate_schema_keywords branches
  const auto d = jsoncons::json::parse(R"({"x": 1})");
  CHECK_THROWS_AS(xsel::query::validate_json_schema(
                      d, jsoncons::json::parse(R"({"type": "bogus"})")),
                  std::runtime_error);
  CHECK(xsel::query::validate_json_schema(
      jsoncons::json("hi"),
      jsoncons::json::parse(R"({"type": ["string", "null"]})")));
  CHECK_THROWS_AS(
      xsel::query::validate_json_schema(
          d, jsoncons::json::parse(R"({"type": ["string", "bogus"]})")),
      std::runtime_error);
  CHECK_THROWS_AS(
      xsel::query::validate_json_schema(
          d, jsoncons::json::parse(R"({"type": ["string", 42]})")),
      std::runtime_error);
  for (const char *bad_nested : {
           R"({"properties": {"a": {"type": "bogus"}}})",
           R"({"$defs": {"A": {"type": "bogus"}}})",
           R"({"definitions": {"A": {"type": "bogus"}}})",
           R"({"items": {"type": "bogus"}})",
           R"({"additionalProperties": {"type": "bogus"}})",
           R"({"not": {"type": "bogus"}})",
           R"({"allOf": [{"type": "bogus"}]})",
           R"({"anyOf": [{"type": "bogus"}]})",
           R"({"oneOf": [{"type": "bogus"}]})",
           R"({"$ref": "#/$defs/Missing"})",
       }) {
    INFO("schema=" << bad_nested);
    CHECK_THROWS_AS(
        xsel::query::validate_json_schema(d, jsoncons::json::parse(bad_nested)),
        std::runtime_error);
  }
  CHECK(xsel::query::validate_json_schema(d, jsoncons::json(true)));
  CHECK_FALSE(xsel::query::validate_json_schema(d, jsoncons::json(false)));

  // CSV options: trim=false, custom delimiter, assume_header=false, empty [], \r/\n in keys, nested arrays
  xsel::query::CsvOptions csv_opts;
  csv_opts.trim = false;
  csv_opts.delimiter = ';';
  const auto untrimmed = xsel::query::decode_csv("a;b\n 1 ; x \n", csv_opts);
  CHECK(untrimmed[0]["b"].as<std::string>() == " x ");

  csv_opts.assume_header = false;
  const auto no_hdr = xsel::query::decode_csv("1;2\n3;4\n", csv_opts);
  REQUIRE(no_hdr.is_array());
  CHECK(no_hdr.size() == 2);

  CHECK(xsel::query::encode_csv(jsoncons::json::array()).empty());
  const auto cr_arr = jsoncons::json::parse(R"([{"k\r\n": "v\r1", "arr": [1, 2]}])");
  const auto csv_cr = xsel::query::encode_csv(cr_arr);
  CHECK(csv_cr.find("v\r1") != std::string::npos);

  // Unsupported QueryDialect and invalid evaluate()
  CHECK_THROWS_AS(
      xsel::query::evaluate(static_cast<xsel::query::QueryDialect>(99), d, "x"),
      std::runtime_error);
  CHECK_THROWS_AS(
      xsel::query::evaluate(xsel::query::QueryDialect::JmesPath, d, "a."),
      std::runtime_error);
}


TEST_CASE("Expanded TDD: json_query special keys, CSV CRLF/quotes, and schema combinators",
          "[query][tdd][edge]") {
  // Special characters and unicode keys in JMESPath / JSONPath
  const auto doc = jsoncons::json::parse(
      R"({"café": {"price-usd": 19.5}, "items": [{"id": 1}, {"id": 2}]})");
  const auto jp = xsel::query::evaluate_jmespath(doc, R"("café"."price-usd")");
  CHECK(jp.as<double>() == 19.5);

  const auto jpath = xsel::query::evaluate_jsonpath(doc, "$.items[?(@.id > 1)].id");
  REQUIRE(jpath.is_array());
  REQUIRE(jpath.size() == 1);
  CHECK(jpath[0].as<int>() == 2);

  // Empty array JMESPath/JSONPath
  const auto empty_arr = jsoncons::json::array();
  CHECK(xsel::query::evaluate_jmespath(empty_arr, "[0]").is_null());
  CHECK(xsel::query::evaluate_jsonpath(empty_arr, "$[*]").empty());

  // CSV with CRLF, embedded quotes, and single-column rows
  xsel::query::CsvOptions opts;
  const auto csv_rows = xsel::query::decode_csv("col\r\n\"a\"\"b\"\r\n\"c,d\"\r\n", opts);
  REQUIRE(csv_rows.is_array());
  REQUIRE(csv_rows.size() == 2);
  CHECK(csv_rows[0]["col"].as<std::string>() == "a\"b");
  CHECK(csv_rows[1]["col"].as<std::string>() == "c,d");

  // Schema combinators: oneOf / anyOf / allOf
  const auto schema = jsoncons::json::parse(R"({
    "type": "object",
    "required": ["val"],
    "properties": {
      "val": {
        "oneOf": [{"type": "integer", "minimum": 10}, {"type": "string", "minLength": 3}]
      }
    }
  })");
  CHECK(xsel::query::validate_json_schema(jsoncons::json::parse(R"({"val": 12})"), schema));
  CHECK(xsel::query::validate_json_schema(jsoncons::json::parse(R"({"val": "abc"})"), schema));
  CHECK_FALSE(xsel::query::validate_json_schema(jsoncons::json::parse(R"({"val": 5})"), schema));
  CHECK_FALSE(xsel::query::validate_json_schema(jsoncons::json::parse(R"({"val": "a"})"), schema));
}

TEST_CASE("json_query depth bounds prevent stack overflow on deep JSON/schemas",
          "[query][security]") {
  jsoncons::json deep = "x";
  for (int i = 0; i < 600; ++i) {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(deep));
    deep = std::move(arr);
  }
  CHECK_THROWS_AS(xsel::query::encode_csv(deep), std::runtime_error);

  jsoncons::json deep_schema = jsoncons::json::object();
  deep_schema["type"] = "string";
  for (int i = 0; i < 600; ++i) {
    jsoncons::json wrapper = jsoncons::json::object();
    wrapper["items"] = std::move(deep_schema);
    deep_schema = std::move(wrapper);
  }
  CHECK_THROWS_AS(
      xsel::query::validate_json_schema(jsoncons::json("a"), deep_schema),
      std::runtime_error);
}
