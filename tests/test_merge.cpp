#include "scraper/dsl_parser.hpp"
#include "scraper/merge.hpp"
#include <catch2/catch_test_macros.hpp>

TEST_CASE("split_dict_path handles escaped dots", "[merge]") {
  const auto segs = scraper::split_dict_path(R"(user.profile\.meta.name)", true);
  REQUIRE(segs.size() == 3);
  CHECK(segs[0] == "user");
  CHECK(segs[1] == "profile.meta");
  CHECK(segs[2] == "name");
}

TEST_CASE("insert_into_json supports InsertMode variants", "[merge]") {
  jsoncons::json dest = jsoncons::json::object();

  scraper::insert_into_json(dest, "tags", jsoncons::json("news"),
                            {scraper::InsertMode::AppendToList});
  scraper::insert_into_json(dest, "tags", jsoncons::json("tech"),
                            {scraper::InsertMode::AppendToList});
  REQUIRE(dest["tags"].is_array());
  CHECK(dest["tags"].size() == 2);

  scraper::insert_into_json(dest, "meta.count", jsoncons::json(10),
                            {scraper::InsertMode::Overwrite});
  scraper::insert_into_json(dest, "meta.count", jsoncons::json(20),
                            {scraper::InsertMode::Overwrite});
  CHECK(dest["meta"]["count"].as<int64_t>() == 20);

  scraper::insert_into_json(dest, "item", jsoncons::json("first"),
                            {scraper::InsertMode::UniqueSuffix});
  scraper::insert_into_json(dest, "item", jsoncons::json("second"),
                            {scraper::InsertMode::UniqueSuffix});
  CHECK(dest["item"].as<std::string>() == "first");
  CHECK(dest["item_0"].as<std::string>() == "second");
}

TEST_CASE("merge_into transforms @key/@value objects", "[merge]") {
  jsoncons::json dest = jsoncons::json::object();
  jsoncons::json item = jsoncons::json::parse(R"({"@key": "price", "@value": 19.99})");
  scraper::merge_into(dest, std::move(item));
  REQUIRE(dest.contains("price"));
  CHECK(dest["price"].as<double>() == 19.99);
}

TEST_CASE("has_no_common_key and merge_into handle Merge mode and arrays",
          "[merge]") {
  const auto a = jsoncons::json::parse(R"({"x": 1, "y": 2})");
  const auto b = jsoncons::json::parse(R"({"z": 3})");
  const auto c = jsoncons::json::parse(R"({"y": 9})");
  CHECK(scraper::has_no_common_key(a, b));
  CHECK_FALSE(scraper::has_no_common_key(a, c));

  // InsertMode::Merge recursively merges nested objects
  jsoncons::json dest = jsoncons::json::parse(R"({"meta": {"a": 1}, "tags": ["x"]})");
  jsoncons::json other = jsoncons::json::parse(R"({"meta": {"b": 2}, "tags": ["y"]})");
  scraper::merge_into(dest, std::move(other), scraper::InsertMode::Merge);
  CHECK(dest["meta"]["a"].as<int64_t>() == 1);
  CHECK(dest["meta"]["b"].as<int64_t>() == 2);
  REQUIRE(dest["tags"].is_array());
  CHECK(dest["tags"].size() == 2);

  // Array + scalar merge
  jsoncons::json arr = jsoncons::json::parse("[1, 2]");
  scraper::merge_into(arr, jsoncons::json(3));
  REQUIRE(arr.is_array());
  CHECK(arr.size() == 3);

  // Incomplete @key without @value is stripped
  jsoncons::json orphan = jsoncons::json::parse(R"({"@key": "only_key", "keep": 1})");
  scraper::preprocess_key_value(orphan);
  CHECK_FALSE(orphan.contains("@key"));
  CHECK(orphan["keep"].as<int64_t>() == 1);
}

TEST_CASE("merge_item_at_path handles nested object and array destinations",
          "[merge]") {
  jsoncons::json obj = jsoncons::json::null();
  scraper::merge_item_at_path(obj, {"a", "b"}, jsoncons::json(42));
  REQUIRE(obj.is_object());
  CHECK(obj["a"]["b"].as<int>() == 42);

  jsoncons::json arr = jsoncons::json::array();
  scraper::merge_item_at_path(arr, {"item", "name"}, jsoncons::json("Widget"));
  REQUIRE(arr.is_array());
  REQUIRE(arr.size() == 1);
  CHECK(arr[0]["item"]["name"].as<std::string>() == "Widget");
}

TEST_CASE("merge handles path edge cases, allow_empty, @key/@value variants, and depth limits",
          "[merge][edge]") {
  // nested_path=false keeps dots literal; trailing backslash preserved
  const auto lit = scraper::split_dict_path("a.b.c", false);
  REQUIRE(lit.size() == 1);
  CHECK(lit[0] == "a.b.c");

  const auto bs = scraper::split_dict_path(R"(a\)", true);
  REQUIRE(bs.size() == 1);
  CHECK(bs[0] == R"(a\)");

  // allow_empty=false skips empty values; allow_empty=true inserts them
  jsoncons::json dest = jsoncons::json::object();
  scraper::insert_into_json(dest, "empty_skip", jsoncons::json(""),
                            {scraper::InsertMode::Overwrite, false, true});
  CHECK_FALSE(dest.contains("empty_skip"));
  scraper::insert_into_json(dest, "empty_keep", jsoncons::json(""),
                            {scraper::InsertMode::Overwrite, true, true});
  REQUIRE(dest.contains("empty_keep"));
  CHECK(dest["empty_keep"].as<std::string>().empty());

  // Intermediate non-object segment is replaced by object
  dest["a"] = 123;
  scraper::insert_into_json(dest, "a.b", jsoncons::json("ok"),
                            {scraper::InsertMode::Overwrite});
  REQUIRE(dest["a"].is_object());
  CHECK(dest["a"]["b"].as<std::string>() == "ok");

  // @value without @key and empty @key are stripped
  jsoncons::json kv_edge = jsoncons::json::parse(
      R"({"@value": 10, "nested": {"@key": "", "@value": 5, "ok": 1}})");
  scraper::preprocess_key_value(kv_edge);
  CHECK_FALSE(kv_edge.contains("@value"));
  CHECK_FALSE(kv_edge["nested"].contains("@key"));
  CHECK(kv_edge["nested"]["ok"].as<int>() == 1);

  // Scalar + scalar merge_into produces array
  jsoncons::json s = jsoncons::json("first");
  scraper::merge_into(s, jsoncons::json("second"));
  REQUIRE(s.is_array());
  CHECK(s.size() == 2);

  // Depth limit guard
  jsoncons::json deep = 1;
  for (int i = 0; i < xsel::common::MAX_JSON_DEPTH + 5; ++i) {
    jsoncons::json wrap = jsoncons::json::array();
    wrap.push_back(std::move(deep));
    deep = std::move(wrap);
  }
  jsoncons::json target = jsoncons::json::object();
  CHECK_THROWS_AS(scraper::merge_into(target, std::move(deep)),
                  std::runtime_error);
}

TEST_CASE("merge_into handles nested @key/@value and Merge mode conflicts",
          "[merge][edge]") {
  // @key/@value pairs nested inside arrays are expanded
  jsoncons::json dest = jsoncons::json::object();
  jsoncons::json item = jsoncons::json::parse(
      R"({"list": [{"@key": "a", "@value": 1}, {"@key": "b", "@value": 2}]})");
  scraper::merge_into(dest, std::move(item));
  REQUIRE(dest.contains("list"));
  REQUIRE(dest["list"].is_array());
  CHECK(dest["list"].size() == 2);
  CHECK(dest["list"][0]["a"].as<int>() == 1);
  CHECK(dest["list"][1]["b"].as<int>() == 2);

  // Merge mode: scalar vs object conflict does not drop data or crash
  jsoncons::json d = jsoncons::json::parse(R"({"x": 1})");
  scraper::merge_into(d, jsoncons::json::parse(R"({"x": {"y": 2}})"),
                      scraper::InsertMode::Merge);
  REQUIRE(d.contains("x"));
  CHECK(d.size() == 1);
  REQUIRE(d["x"].is_array());
  REQUIRE(d["x"].size() == 2);
  CHECK(d["x"][0].as<int>() == 1);
  CHECK(d["x"][1]["y"].as<int>() == 2);

  // Merge of null / empty object leaves destination unchanged
  jsoncons::json keep = jsoncons::json::parse(R"({"k": 1})");
  scraper::merge_into(keep, jsoncons::json::object(), scraper::InsertMode::Merge);
  CHECK(keep == jsoncons::json::parse(R"({"k": 1})"));
}

TEST_CASE("split_dict_path edge cases: empty, leading/trailing/double dots",
          "[merge][edge]") {
  const auto empty_seg = scraper::split_dict_path("", true);
  REQUIRE(empty_seg.size() == 1);
  CHECK(empty_seg[0].empty());
  const auto dbl = scraper::split_dict_path("a..b", true);
  REQUIRE(dbl.size() == 3);
  CHECK(dbl[0] == "a");
  CHECK(dbl[1].empty());
  CHECK(dbl[2] == "b");
  const auto esc_end = scraper::split_dict_path(R"(a\.b\.)", true);
  REQUIRE(esc_end.size() == 1);
  CHECK(esc_end[0] == "a.b.");
}

TEST_CASE("merge_item_at_path rejects excessive path depth", "[merge][edge]") {
  std::vector<std::string> path(xsel::common::MAX_JSON_DEPTH + 5, "k");
  jsoncons::json root = jsoncons::json::object();
  CHECK_THROWS_AS(scraper::merge_item_at_path(root, path, jsoncons::json(1)),
                  std::runtime_error);
}

TEST_CASE("insert_into_json UniqueSuffix and AppendToList on existing scalar",
          "[merge][edge]") {
  jsoncons::json dest = jsoncons::json::object();
  for (int i = 0; i < 4; ++i) {
    scraper::insert_into_json(dest, "k", jsoncons::json(i),
                              {scraper::InsertMode::UniqueSuffix});
  }
  CHECK(dest["k"].as<int>() == 0);
  CHECK(dest["k_0"].as<int>() == 1);
  CHECK(dest["k_1"].as<int>() == 2);
  CHECK(dest["k_2"].as<int>() == 3);

  jsoncons::json d2 = jsoncons::json::parse(R"({"t": "one"})");
  scraper::insert_into_json(d2, "t", jsoncons::json("two"),
                            {scraper::InsertMode::AppendToList});
  REQUIRE(d2["t"].is_array());
  REQUIRE(d2["t"].size() == 2);
  CHECK(d2["t"][0].as<std::string>() == "one");
  CHECK(d2["t"][1].as<std::string>() == "two");
}

TEST_CASE("DSL merge model: escaped dot, UniqueSuffix, @key/@value, and multi-node merge",
          "[merge][dsl][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("escaped dot in DSL set produces literal dot key") {
    auto s = parser.parse(R"(s = Scraper().select('h1').text().set('a\\.b'))");
    const auto res = s.at("s").scrape_from_string("<h1>x</h1>");
    REQUIRE(res.contains("a.b"));
    CHECK(res["a.b"].as<std::string>() == "x");
  }

  SECTION("repeated set on same key inside one extractor uses UniqueSuffix") {
    auto s = parser.parse(
        "s = Scraper().select('h1').text().set('t').text().set('t')");
    const auto res = s.at("s").scrape_from_string("<h1>x</h1>");
    REQUIRE(res.is_object());
    CHECK(res["t"].as<std::string>() == "x");
    CHECK(res["t_0"].as<std::string>() == "x");
  }

  SECTION("@key/@value collapse and dangling @value erasure") {
    auto s1 = parser.parse(R"(
      s = Scraper().select('ul') {
        each('li') { find('b') -> '@key' | find('i') -> '@value' }
      }
    )");
    const auto r1 = s1.at("s").scrape_from_string("<ul><li><b>W</b><i>1kg</i></li></ul>");
    REQUIRE(r1.contains("W"));
    CHECK(r1["W"].as<std::string>() == "1kg");

    const auto r2 = s1.at("s").scrape_from_string("<ul><li><i>orphan</i></li></ul>");
    CHECK_FALSE(r2.contains("@value"));
  }

  SECTION("disjoint keys merge to root and overlapping keys become array") {
    auto s1 = parser.parse(
        "s = Scraper() | $('h1') { text -> 'title' } | $('.price') { text -> 'price' }");
    const auto r1 = s1.at("s").scrape_from_string("<h1>x</h1><span class='price'>$5</span>");
    CHECK(r1["title"].as<std::string>() == "x");
    CHECK(r1["price"].as<std::string>() == "$5");

    auto s2 = parser.parse("s = Scraper().select('div.card') { find('h2') -> 'title' }");
    const auto r2 = s2.at("s").scrape_from_string(
        "<div class='card'><h2>A</h2></div><div class='card'><h2>B</h2></div>");
    REQUIRE(r2.is_array());
    REQUIRE(r2.size() == 2);
    CHECK(r2[0]["title"].as<std::string>() == "A");
    CHECK(r2[1]["title"].as<std::string>() == "B");
  }

  SECTION("top-level omit_keys runs once even on 0-match selector") {
    auto s = parser.parse(
        "s = Scraper() | $('.absent') { text -> 'b' } | $('h1') { text -> 'a' } | omit_keys(['a'])");
    const auto res = s.at("s").scrape_from_string("<h1>x</h1>");
    CHECK_FALSE(res.contains("a"));
    CHECK_FALSE(res.contains("b"));
  }
}

TEST_CASE("merge_into const overloads, insert_into_json on null/array/scalar, and @key modes",
          "[merge][edge]") {
  // Const lvalue ref overloads
  jsoncons::json dest = jsoncons::json::object();
  const jsoncons::json src = jsoncons::json::parse(R"({"k": 1})");
  scraper::merge_into(dest, src);
  CHECK(dest["k"].as<int>() == 1);
  const jsoncons::json src2 = jsoncons::json::parse(R"({"k": 2})");
  scraper::merge_into(dest, src2, scraper::InsertMode::Merge);
  CHECK(dest["k"].is_array());
  CHECK(dest["k"].size() == 2);

  // insert_into_json on null, array, scalar, and depth limit
  jsoncons::json null_dest = jsoncons::json::null();
  scraper::insert_into_json(null_dest, "a.b", jsoncons::json(1),
                            {scraper::InsertMode::Default, false, true});
  CHECK(null_dest["a"]["b"].as<int>() == 1);

  jsoncons::json arr_dest = jsoncons::json::array();
  scraper::insert_into_json(arr_dest, "", jsoncons::json(10));
  scraper::insert_into_json(arr_dest, "k", jsoncons::json(20));
  REQUIRE(arr_dest.size() == 2);
  CHECK(arr_dest[0].as<int>() == 10);
  CHECK(arr_dest[1]["k"].as<int>() == 20);

  jsoncons::json scalar_dest(5);
  scraper::insert_into_json(scalar_dest, "k", jsoncons::json(9));
  CHECK(scalar_dest.as<int>() == 5);

  std::string deep_key;
  for (size_t i = 0; i <= xsel::common::MAX_JSON_DEPTH + 2; ++i) {
    if (i > 0) deep_key += '.';
    deep_key += 'k';
  }
  jsoncons::json d_depth = jsoncons::json::object();
  CHECK_THROWS_AS(scraper::insert_into_json(d_depth, deep_key, jsoncons::json(1),
                                            {scraper::InsertMode::Default, false, true}),
                  std::runtime_error);

  // AppendToList with incoming array & merge_into(arr1, arr2)
  jsoncons::json list_dest = jsoncons::json::parse(R"({"x": 1})");
  scraper::insert_into_json(list_dest, "x", jsoncons::json::parse("[2, 3]"),
                            {scraper::InsertMode::AppendToList});
  REQUIRE(list_dest["x"].is_array());
  CHECK(list_dest["x"].size() == 3);

  jsoncons::json a1 = jsoncons::json::parse("[1]");
  scraper::merge_into(a1, jsoncons::json::parse("[2, 3]"));
  REQUIRE(a1.is_array());
  CHECK(a1.size() == 3);

  // Other becomes empty after @value erasure -> dest unchanged
  jsoncons::json d_keep = jsoncons::json::parse(R"({"a": 1})");
  scraper::merge_into(d_keep, jsoncons::json::parse(R"({"@value": "orphan"})"));
  CHECK(d_keep == jsoncons::json::parse(R"({"a": 1})"));

  // has_no_common_key on non-objects
  CHECK(scraper::has_no_common_key(jsoncons::json::array(),
                                   jsoncons::json::object()));
}

TEST_CASE("Slice 2 TDD: merge_into empty other, nested merge_item_at_path, and @key/@value",
          "[merge][slice2][tdd]") {
  jsoncons::json dest = jsoncons::json::parse(R"({"x": 1})");
  const jsoncons::json empty_obj = jsoncons::json::object();
  scraper::merge_into(dest, empty_obj);
  CHECK(dest == jsoncons::json::parse(R"({"x": 1})"));

  scraper::merge_item_at_path(dest, {"a", "b", "c"},
                              jsoncons::json::parse(R"({"k": 42})"));
  CHECK(dest["a"]["b"]["c"]["k"].as<int>() == 42);

  jsoncons::json kv_obj =
      jsoncons::json::parse(R"({"@key": "price", "@value": 99, "keep": true})");
  scraper::preprocess_key_value(kv_obj);
  CHECK(kv_obj["price"].as<int>() == 99);
  CHECK(kv_obj["keep"].as<bool>() == true);
  CHECK_FALSE(kv_obj.contains("@key"));
  CHECK_FALSE(kv_obj.contains("@value"));
}


TEST_CASE("Expanded TDD: merge escaped paths, UniqueSuffix chains, and nested conflicts",
          "[merge][tdd][edge]") {
  // Consecutive escaped dots and trailing backslash
  CHECK(scraper::split_dict_path(R"(a\.\.b.c)") ==
        std::vector<std::string>{"a..b", "c"});
  CHECK(scraper::split_dict_path(R"(a.b\)") ==
        std::vector<std::string>{"a", "b\\"});

  // UniqueSuffix collision chain: k -> k_0 -> k_1
  jsoncons::json obj = jsoncons::json::object();
  scraper::InsertOptions uniq_opts;
  uniq_opts.mode = scraper::InsertMode::UniqueSuffix;
  scraper::insert_into_json(obj, "k", jsoncons::json(1), uniq_opts);
  scraper::insert_into_json(obj, "k", jsoncons::json(2), uniq_opts);
  scraper::insert_into_json(obj, "k", jsoncons::json(3), uniq_opts);
  CHECK(obj["k"].as<int>() == 1);
  CHECK(obj["k_0"].as<int>() == 2);
  CHECK(obj["k_1"].as<int>() == 3);

  // Overwrite with allow_empty = true vs false
  scraper::InsertOptions empty_opts;
  empty_opts.mode = scraper::InsertMode::Overwrite;
  empty_opts.allow_empty = true;
  jsoncons::json kf = jsoncons::json::object();
  scraper::insert_into_json(kf, "x", jsoncons::json(""), empty_opts);
  REQUIRE(kf.contains("x"));
  CHECK(kf["x"].as<std::string>().empty());
  empty_opts.allow_empty = false;
  scraper::insert_into_json(kf, "y", jsoncons::json(""), empty_opts);
  CHECK_FALSE(kf.contains("y"));

  // Nested @key/@value inside arrays
  jsoncons::json nested = jsoncons::json::parse(
      R"({"items": [{"@key": "a", "@value": 1}, {"@key": "b", "@value": 2}]})");
  scraper::preprocess_key_value(nested);
  CHECK(nested["items"][0]["a"].as<int>() == 1);
  CHECK(nested["items"][1]["b"].as<int>() == 2);
}

TEST_CASE("insert_into_json AppendToList combines scalar and array values",
          "[merge][tdd]") {
  scraper::InsertOptions opts;
  opts.mode = scraper::InsertMode::AppendToList;

  jsoncons::json obj = jsoncons::json::object();
  // scalar + scalar -> [1, 2]
  scraper::insert_into_json(obj, "s_s", jsoncons::json(1), opts);
  scraper::insert_into_json(obj, "s_s", jsoncons::json(2), opts);
  REQUIRE(obj["s_s"].is_array());
  REQUIRE(obj["s_s"].size() == 2);
  CHECK(obj["s_s"][0].as<int>() == 1);
  CHECK(obj["s_s"][1].as<int>() == 2);

  // scalar + array -> [1, 2, 3]
  jsoncons::json arr23 = jsoncons::json::array();
  arr23.push_back(2);
  arr23.push_back(3);
  scraper::insert_into_json(obj, "s_a", jsoncons::json(1), opts);
  scraper::insert_into_json(obj, "s_a", std::move(arr23), opts);
  REQUIRE(obj["s_a"].is_array());
  REQUIRE(obj["s_a"].size() == 3);
  CHECK(obj["s_a"][2].as<int>() == 3);

  // array + scalar -> [1, 2, 3]
  jsoncons::json arr12 = jsoncons::json::array();
  arr12.push_back(1);
  arr12.push_back(2);
  scraper::insert_into_json(obj, "a_s", std::move(arr12), opts);
  scraper::insert_into_json(obj, "a_s", jsoncons::json(3), opts);
  REQUIRE(obj["a_s"].is_array());
  REQUIRE(obj["a_s"].size() == 3);
  CHECK(obj["a_s"][2].as<int>() == 3);

  // array + array -> [1, 2, 3, 4]
  jsoncons::json arr1 = jsoncons::json::array();
  arr1.push_back(1);
  arr1.push_back(2);
  jsoncons::json arr2 = jsoncons::json::array();
  arr2.push_back(3);
  arr2.push_back(4);
  scraper::insert_into_json(obj, "a_a", std::move(arr1), opts);
  scraper::insert_into_json(obj, "a_a", std::move(arr2), opts);
  REQUIRE(obj["a_a"].is_array());
  REQUIRE(obj["a_a"].size() == 4);
  CHECK(obj["a_a"][3].as<int>() == 4);
}
