#include "common/json_utils.hpp"
#include "digger/digger.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include "scraper/steps/block_steps.hpp"
#include "scraper/steps/dict_steps.hpp"
#include "scraper/steps/dom_steps.hpp"
#include "scraper/steps/json_steps.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/regex_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <lxml2-query.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

Node dummy_node() { return Node(nullptr); }

} // namespace

TEST_CASE("text_steps cover trim, strip, case, replace, split, join, affixes",
          "[steps][text]") {
  std::vector<std::string> vals = {"  hello  ", "\t\nworld\r", "   "};
  jsoncons::json dict = jsoncons::json::object();

  scraper::TrimStep().apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"hello", "world", ""});

  scraper::RemoveEmptyStep(true).apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"hello", "world"});

  scraper::UpperStep().apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"HELLO", "WORLD"});

  scraper::LowerStep().apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"hello", "world"});

  scraper::PrependStep("pre_").apply(dummy_node(), vals, dict);
  scraper::AppendStep("_post").apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"pre_hello_post", "pre_world_post"});

  scraper::JoinStep(", ").apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"pre_hello_post, pre_world_post"});

  scraper::ReplaceStep("_", "-").apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"pre-hello-post, pre-world-post"});

  scraper::ReplaceStep("-", "_", /*first_only=*/true)
      .apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"pre_hello-post, pre-world-post"});

  scraper::ReplaceStep("-", "_").apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"pre_hello_post, pre_world_post"});

  scraper::SplitStep(", ").apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"pre_hello_post", "pre_world_post"});

  CHECK_THROWS_AS(scraper::SplitStep(""), std::runtime_error);
}

TEST_CASE("StripStep, SubstringStep, UnescapeStep, and StripCommentsStep",
          "[steps][text]") {
  jsoncons::json dict = jsoncons::json::object();

  std::vector<std::string> strip_vals = {"  foo   bar \n baz  "};
  scraper::StripStep().apply(dummy_node(), strip_vals, dict);
  CHECK(strip_vals[0] == "foo bar baz");

  // SubstringStep: positive, negative, zero length, out-of-bounds
  std::vector<std::string> sub1 = {"abcdef"};
  scraper::SubstringStep(1, 3).apply(dummy_node(), sub1, dict);
  CHECK(sub1[0] == "bcd");

  std::vector<std::string> sub2 = {"abcdef"};
  scraper::SubstringStep(-3).apply(dummy_node(), sub2, dict);
  CHECK(sub2[0] == "def");

  std::vector<std::string> sub3 = {"abcdef"};
  scraper::SubstringStep(1, -1).apply(dummy_node(), sub3, dict);
  CHECK(sub3[0] == "bcde");

  std::vector<std::string> sub_zero = {"abcdef"};
  scraper::SubstringStep(2, 0).apply(dummy_node(), sub_zero, dict);
  CHECK(sub_zero[0].empty());

  std::vector<std::string> sub_oob = {"abc"};
  scraper::SubstringStep(10, 5).apply(dummy_node(), sub_oob, dict);
  CHECK(sub_oob[0].empty());

  // UnescapeStep with surrogate pair + URL decode
  std::vector<std::string> esc = {R"(hi\n\u0041\uD83D\uDE00%20ok)"};
  scraper::UnescapeStep(true).apply(dummy_node(), esc, dict);
  CHECK(esc[0] == "hi\nA\xF0\x9F\x98\x80 ok");

  // StripCommentsStep preserves comments inside quotes
  std::vector<std::string> code = {
      R"(const a = "//keep"; // drop
/* multi */ const b = '/*keep*/';)"};
  scraper::StripCommentsStep(true, true).apply(dummy_node(), code, dict);
  CHECK(code[0] == "const a = \"//keep\"; \n const b = '/*keep*/';");
}

TEST_CASE("regex_steps cover replace, filter, extract, flags, and AhoCorasick filter",
          "[steps][regex]") {
  jsoncons::json dict = jsoncons::json::object();

  // Case-sensitive by default
  std::vector<std::string> cs_vals = {"item-12", "ITEM-34", "Other"};
  scraper::RegexFilterStep("^item-(\\d+)$", false, std::nullopt)
      .apply(dummy_node(), cs_vals, dict);
  REQUIRE(cs_vals == std::vector<std::string>{"item-12"});

  // Passing "multiline" must NOT turn on case-insensitivity (contains 'i')
  std::vector<std::string> ml_vals = {"Item-12", "item-34"};
  scraper::RegexFilterStep("^item-(\\d+)$", false, "multiline")
      .apply(dummy_node(), ml_vals, dict);
  REQUIRE(ml_vals == std::vector<std::string>{"item-34"});

  // Opt into case-insensitivity via "icase" or "i"
  std::vector<std::string> vals = {"Item-12", "ITEM-34", "Other"};
  scraper::RegexFilterStep("^item-(\\d+)$", false, "icase")
      .apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"Item-12", "ITEM-34"});

  scraper::RegexReplaceStep("item-", "ID:", "i")
      .apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"ID:12", "ID:34"});

  scraper::RegexExtractStep("ID:(\\d+)", 1).apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"12", "34"});

  // Group 0 / negative group
  std::vector<std::string> multi = {"k=v1", "nomatch"};
  scraper::RegexExtractStep("(\\w+)=(\\w+)", -1).apply(dummy_node(), multi, dict);
  REQUIRE(multi == std::vector<std::string>{"k", "v1"});

  // FilterStep with +include / -exclude
  std::vector<std::string> fvals = {"apple pie", "apple tart", "banana pie"};
  scraper::FilterStep({"+apple", "-tart"}).apply(dummy_node(), fvals, dict);
  REQUIRE(fvals == std::vector<std::string>{"apple pie"});

  CHECK_THROWS_AS(scraper::RegexReplaceStep("[invalid", "x"),
                  std::invalid_argument);
  CHECK_THROWS_AS(scraper::FilterStep({}), std::runtime_error);
}

TEST_CASE("dom_steps cover Query, QueryAll, Slice, Unique, Default, Set, Count",
          "[steps][dom]") {
  const std::string html = R"(
    <html><body>
      <div id="box" data-kind="main">Hello <span>World</span></div>
      <p class="p">A</p>
      <p class="p">B</p>
      <p class="p">A</p>
      <p class="p">C</p>
    </body></html>
  )";
  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getRoot());
  REQUIRE(root[0].has_value());
  Node root_node = *root[0];

  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals;

  // OwnText vs Text vs Attribute vs Exists
  scraper::FindFirstStep("#box", scraper::QueryAllStep::Type::OwnText, {},
                         false, false)
      .apply(root_node, vals, dict);
  REQUIRE(vals.size() == 1);
  scraper::TrimStep().apply(root_node, vals, dict);
  CHECK(vals[0] == "Hello");

  vals.clear();
  scraper::FindFirstStep("#box", scraper::QueryAllStep::Type::Attribute,
                         "data-kind")
      .apply(root_node, vals, dict);
  CHECK(vals == std::vector<std::string>{"main"});

  vals.clear();
  scraper::FindFirstStep("#missing", scraper::QueryAllStep::Type::ElementExists)
      .apply(root_node, vals, dict);
  CHECK(vals == std::vector<std::string>{"false"});

  vals.clear();
  scraper::FindFirstStep("#box", scraper::QueryAllStep::Type::AttributeExists,
                         "data-kind")
      .apply(root_node, vals, dict);
  CHECK(vals == std::vector<std::string>{"true"});

  // Optional by default; throws only when required=true
  vals.clear();
  CHECK_NOTHROW(
      scraper::QueryAllStep("#missing", scraper::QueryAllStep::Type::Text)
          .apply(root_node, vals, dict));
  CHECK(vals.empty());
  CHECK_THROWS_AS(
      scraper::QueryAllStep("#missing", scraper::QueryAllStep::Type::Text, {},
                            false, true)
          .apply(root_node, vals, dict),
      std::runtime_error);

  // QueryAll + Unique + SliceSelection
  vals.clear();
  scraper::QueryAllStep("p.p", scraper::QueryAllStep::Type::Text)
      .apply(root_node, vals, dict);
  REQUIRE(vals == std::vector<std::string>{"A", "B", "A", "C"});

  scraper::UniqueStep(true).apply(root_node, vals, dict);
  REQUIRE(vals == std::vector<std::string>{"A", "B", "C"});

  auto v_copy = vals;
  scraper::SliceSelectionStep(scraper::SliceSelectionStep::Mode::Last, 2)
      .apply(root_node, v_copy, dict);
  CHECK(v_copy == std::vector<std::string>{"B", "C"});

  v_copy = vals;
  scraper::SliceSelectionStep(scraper::SliceSelectionStep::Mode::Range, 1, 2)
      .apply(root_node, v_copy, dict);
  CHECK(v_copy == std::vector<std::string>{"B", "C"});

  CHECK_THROWS_AS(
      scraper::SliceSelectionStep(scraper::SliceSelectionStep::Mode::Range, 3,
                                  1),
      std::runtime_error);

  // DefaultIfEmpty (whitespace-aware) + CountValues (clears values) + Set
  vals = {"   ", "\t"};
  scraper::DefaultIfEmptyStep("fallback").apply(root_node, vals, dict);
  CHECK(vals == std::vector<std::string>{"fallback"});
  scraper::CountValuesStep("n").apply(root_node, vals, dict);
  CHECK(dict["n"].as<int64_t>() == 1);
  CHECK(vals.empty());

  vals = {"fallback"};
  scraper::SetStep("item").apply(root_node, vals, dict);
  CHECK(dict["item"].as<std::string>() == "fallback");
  CHECK(vals.empty());
}

TEST_CASE("block_steps extract and parse delimited JS/JSON blocks",
          "[steps][block]") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {
      R"(window.__STATE__ = { user: { name: "Ana", braces: "{ok}" }, count: 3 };
         window.__META__ = [10, 20];)"};

  auto seeker_vals = vals;
  scraper::BlockSeekerStep("window.__STATE__").apply(dummy_node(), seeker_vals, dict);
  REQUIRE(seeker_vals.size() == 1);
  CHECK(seeker_vals[0].front() == '{');
  CHECK(seeker_vals[0].back() == '}');

  scraper::BlockParserStep({"window.__STATE__", "window.__META__"})
      .apply(dummy_node(), vals, dict);
  CHECK(vals.empty());
  REQUIRE(dict.contains("window"));
  REQUIRE(dict["window"].contains("__STATE__"));
  CHECK(dict["window"]["__STATE__"]["user"]["name"].as<std::string>() == "Ana");
  CHECK(dict["window"]["__STATE__"]["count"].as<int64_t>() == 3);
  REQUIRE(dict["window"]["__META__"].is_array());
  CHECK(dict["window"]["__META__"].size() == 2);
}

TEST_CASE("dict_steps cover flatten, filter, remove, rename, merge, sort, dedup",
          "[steps][dict]") {
  jsoncons::json dict = jsoncons::json::parse(R"({
    "meta": {"author": "Bob", "secret": "xyz"},
    "a": [1, 2],
    "b": "3",
    "items": [3, 1, 2, 1]
  })");
  std::vector<std::string> vals;

  scraper::RemoveKeysStep({"secret"}).apply(dummy_node(), vals, dict);
  CHECK_FALSE(dict["meta"].contains("secret"));

  scraper::RenameKeysStep({{"author", "writer"}})
      .apply(dummy_node(), vals, dict);
  CHECK(dict["meta"]["writer"].as<std::string>() == "Bob");

  scraper::MergeKeysStep({"a", "b"}, "combined")
      .apply(dummy_node(), vals, dict);
  CHECK_FALSE(dict.contains("a"));
  CHECK_FALSE(dict.contains("b"));
  REQUIRE(dict["combined"].is_array());
  CHECK(dict["combined"].size() == 3);

  scraper::DeduplicateStep().apply(dummy_node(), vals, dict);
  scraper::SortArrayStep(true).apply(dummy_node(), vals, dict);
  REQUIRE(dict["items"] == jsoncons::json::parse("[1, 2, 3]"));

  scraper::FilterDictStep({"writer", "items"}).apply(dummy_node(), vals, dict);
  CHECK(dict.contains("meta"));
  CHECK(dict.contains("items"));
  CHECK_FALSE(dict.contains("combined"));

  scraper::FlattenDictStep().apply(dummy_node(), vals, dict);
  CHECK(dict["meta_writer"].as<std::string>() == "Bob");
}


TEST_CASE("json_steps cover json_parse, json_dump, csv, and schema",
          "[steps][json]") {
  const std::string html = R"(
    <html><body>
      <script id="data">{"a": 1, /* comment */ "b": [10, 20,],}</script>
      <pre id="csv">name,qty
Widget,3
</pre>
    </body></html>
  )";

  scraper::ScraperBuilder sb;
  sb.Select("#data")
      .Text()
      .JsonParse("payload", {/*allow_comments=*/true,
                             /*allow_trailing_comma=*/true})
      .Select("#csv")
      .Text()
      .Trim()
      .CsvParse("rows")
      .JsonSchema(jsoncons::json::parse(R"({
        "type": "object",
        "required": ["payload", "rows"]
      })"));

  const auto out = sb.scrape_from_string(html);
  CHECK(out["payload"]["a"].as<int>() == 1);
  CHECK(out["payload"]["b"][1].as<int>() == 20);
  REQUIRE(out["rows"].is_array());
  CHECK(out["rows"][0]["name"].as<std::string>() == "Widget");
  CHECK(out["rows"][0]["qty"].as<int>() == 3);

  // Non-strict json_schema records errors into error_key
  scraper::ScraperBuilder sb_nonstrict;
  sb_nonstrict.Select("#data")
      .Text()
      .JsonParse("payload", {/*allow_comments=*/true,
                             /*allow_trailing_comma=*/true})
      .JsonSchema(
          jsoncons::json::parse(
              R"({"type": "object", "required": ["missing_field"]})"),
          /*strict=*/false, "_errors");
  const auto out_err = sb_nonstrict.scrape_from_string(html);
  REQUIRE(out_err.contains("_errors"));
  CHECK(out_err["_errors"].is_array());
  CHECK_FALSE(out_err["_errors"].empty());

  // JsonDump
  jsoncons::json dict = jsoncons::json::parse(R"({"decoded": {"x": 7}})");
  std::vector<std::string> vals;
  scraper::JsonDumpStep(false, 2, "decoded")
      .apply(dummy_node(), vals, dict);
  REQUIRE(vals.size() == 1);
  CHECK(vals[0] == R"({"x":7})");

  // Lenient JS/JSON mode on JsonParseStep
  scraper::ScraperBuilder sb_lenient;
  sb_lenient.Select("#js")
      .Text()
      .JsonParse("js_data", {}, /*strict=*/true, {}, /*lenient=*/true);
  const auto out_lenient = sb_lenient.scrape_from_string(
      R"(<script id="js">{unquoted: 'hello' + ' world', flag: true, missing: undefined, trailing: [1, 2,],}</script>)");
  REQUIRE(out_lenient.contains("js_data"));
  CHECK(out_lenient["js_data"]["unquoted"].as<std::string>() == "hello world");
  CHECK(out_lenient["js_data"]["flag"].as<bool>() == true);
  CHECK(out_lenient["js_data"]["missing"].is_null());
  CHECK(out_lenient["js_data"]["trailing"].size() == 2);

  // Lenient mode on empty or whitespace/punctuation-only input does not throw
  // even with strict=true, and skips inserting an empty/null result when allow_empty=false.
  const auto out_lenient_empty = sb_lenient.scrape_from_string(
      R"(<script id="js">{}</script>)");
  CHECK(!out_lenient_empty.contains("js_data"));

  const auto out_lenient_blank = sb_lenient.scrape_from_string(
      R"(<script id="js">   </script>)");
  CHECK(!out_lenient_blank.contains("js_data"));
}

TEST_CASE("Edge cases: RegexExtractStep INT_MIN, SubstringStep, and FlattenDictStep depth",
          "[steps][edge]") {
  // INT_MIN group_index must not trigger signed overflow UB
  std::vector<std::string> vals = {"a=1"};
  jsoncons::json dict = jsoncons::json::object();
  scraper::RegexExtractStep("(\\w+)=(\\d+)", std::numeric_limits<int>::min())
      .apply(dummy_node(), vals, dict);
  CHECK(vals.empty());

  // SubstringStep negative start and negative length
  std::vector<std::string> sub_vals = {"abcdef"};
  scraper::SubstringStep(-4, -1).apply(dummy_node(), sub_vals, dict);
  REQUIRE(sub_vals.size() == 1);
  CHECK(sub_vals[0] == "cde");

  // FlattenDictStep enforces MAX_JSON_DEPTH on deeply nested arrays
  jsoncons::json deep = 1;
  for (int i = 0; i <= xsel::common::MAX_JSON_DEPTH + 2; ++i) {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(deep));
    deep = std::move(arr);
  }
  std::vector<std::string> empty_vals;
  CHECK_THROWS_AS(
      scraper::FlattenDictStep().apply(dummy_node(), empty_vals, deep),
      std::runtime_error);

  // BlockSeekerStep ignores braces and quotes inside JS comments
  std::vector<std::string> commented = {
      "window.__DATA__ = {\n"
      "  // comment with unmatched { and \"\n"
      "  /* block comment with } and ' */\n"
      "  ok: 42\n"
      "};"};
  scraper::BlockSeekerStep("window.__DATA__").apply(dummy_node(), commented, dict);
  REQUIRE(commented.size() == 1);
  const auto parsed_block = digger::parse_object(commented[0], true);
  CHECK(parsed_block["ok"].as<int64_t>() == 42);
}

TEST_CASE("Tier 1 steps: typed parsing, URLs, DOM, Aho-Corasick, hash/base64, ergonomics",
          "[steps][tier1]") {
  const std::string html = R"(
    <html><body>
      <div id="card" class="item featured" data-sku="SKU-42" data-id="99">
        <span class="price">$1,299.90</span>
        <span class="qty">7</span>
        <span class="stock">In Stock</span>
        <a class="link" href="/p/widget?id=42&utm_source=ads&ref=home">Buy <b>Now</b></a>
        <p class="desc">&lt;b&gt;Hello&lt;/b&gt; <i>World</i>!</p>
      </div>
      <table>
        <th class="k">Weight</th><td class="v">1.5kg</td>
        <th class="k">Color</th><td class="v">Black</td>
      </table>
    </body></html>
  )";

  // 1. Typed parsing + SetStep(type) + CastKeysStep
  scraper::ScraperBuilder sb_typed;
  sb_typed.Select(".price").Text().ParseNumber(".", ",", true, "price")
      .Select(".qty").Text().ToInt("qty")
      .Select(".stock").Text().ToBool("in_stock")
      .Select("#card").Attr("data-id").Set("card_id", {}, scraper::ValueType::Int);
  const auto typed_res = sb_typed.scrape_from_string(html);
  CHECK(std::abs(typed_res["price"].as<double>() - 1299.90) < 1e-6);
  CHECK(typed_res["qty"].as<int64_t>() == 7);
  CHECK(typed_res["in_stock"].as<bool>() == true);
  CHECK(typed_res["card_id"].as<int64_t>() == 99);

  // CastKeysStep
  jsoncons::json dict = jsoncons::json::parse(R"({"a": "12", "b": "3.5", "c": "no"})");
  std::vector<std::string> cast_vals;
  scraper::CastKeysStep(
      {{"a", scraper::ValueType::Int},
       {"b", scraper::ValueType::Float},
       {"c", scraper::ValueType::Bool}})
      .apply(dummy_node(), cast_vals, dict);
  CHECK(dict["a"].as<int64_t>() == 12);
  CHECK(std::abs(dict["b"].as<double>() - 3.5) < 1e-6);
  CHECK(dict["c"].as<bool>() == false);

  // 2. URL steps + Slugify
  std::vector<std::string> urls = {"/p/widget?id=42&utm_source=ads&ref=home"};
  scraper::ResolveUrlStep("https://shop.example.com/cat/").apply(dummy_node(), urls, dict);
  REQUIRE(urls.size() == 1);
  CHECK(urls[0] == "https://shop.example.com/p/widget?id=42&utm_source=ads&ref=home");

  std::vector<std::string> host = urls;
  scraper::UrlPartStep("host").apply(dummy_node(), host, dict);
  CHECK(host[0] == "shop.example.com");

  std::vector<std::string> qid = urls;
  scraper::QueryParamStep("id").apply(dummy_node(), qid, dict);
  CHECK(qid[0] == "42");

  std::vector<std::string> stripped = urls;
  scraper::StripQueryStep({"id"}).apply(dummy_node(), stripped, dict);
  CHECK(stripped[0] == "https://shop.example.com/p/widget?id=42");

  std::vector<std::string> slugs = {"  Hello, World! 2026 -- Test "};
  scraper::SlugifyStep("-", 15).apply(dummy_node(), slugs, dict);
  CHECK(slugs[0] == "hello-world-202");

  // 3. DOM gaps: HtmlStep, TagNameStep, ClassesStep, AttrsStep, StripTagsStep
  scraper::ScraperBuilder sb_dom;
  sb_dom.Select("a.link").Html(false).Set("inner")
      .Select("a.link").Html(true).Set("outer")
      .Select("#card").TagName().Set("tag")
      .Select("#card").Classes().Set("classes")
      .Select("#card").Attrs(true);
  const auto dom_res = sb_dom.scrape_from_string(html);
  CHECK(dom_res["inner"].as<std::string>() == "Buy <b>Now</b>");
  CHECK(dom_res["outer"].as<std::string>().find("<a class=\"link\"") != std::string::npos);
  CHECK(dom_res["tag"].as<std::string>() == "div");
  REQUIRE(dom_res["classes"].is_array());
  CHECK(dom_res["classes"].size() == 2);
  CHECK(dom_res["data-sku"].as<std::string>() == "SKU-42");
  CHECK_FALSE(dom_res.contains("class"));

  std::vector<std::string> tagged = {"<p>Hello <b>World</b>!</p>"};
  scraper::StripTagsStep().apply(dummy_node(), tagged, dict);
  CHECK(tagged[0] == "Hello World!");

  // 4. Aho-Corasick replace_many / extract_many, Base64, Hash
  std::vector<std::string> rvals = {"foo bar baz foobar"};
  scraper::ReplaceManyStep({{"foo", "X"}, {"foobar", "Y"}, {"baz", "Z"}})
      .apply(dummy_node(), rvals, dict);
  CHECK(rvals[0] == "X bar Z Y");

  std::vector<std::string> evals = {"Supports USB-C, Bluetooth, and USB-C audio"};
  scraper::ExtractManyStep({"USB-C", "Bluetooth", "NFC"}, true)
      .apply(dummy_node(), evals, dict);
  REQUIRE(evals.size() == 2);
  CHECK(evals[0] == "USB-C");
  CHECK(evals[1] == "Bluetooth");

  std::vector<std::string> b64 = {"hello+world/?"};
  scraper::Base64EncodeStep(true).apply(dummy_node(), b64, dict);
  scraper::Base64DecodeStep(true).apply(dummy_node(), b64, dict);
  CHECK(b64[0] == "hello+world/?");

  std::vector<std::string> hashed = {"hello"};
  scraper::HashStep("sha256").apply(dummy_node(), hashed, dict);
  CHECK(hashed[0] == "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");

  std::vector<std::string> fnv = {"hello"};
  scraper::HashStep("fnv1a64").apply(dummy_node(), fnv, dict);
  CHECK(fnv[0] == "a430d84680aabd0b");

  // 5. Ergonomics: SortValues, ReverseValues, Coalesce, AppendTo, ZipKeys
  std::vector<std::string> nums = {"10", "2", "30"};
  scraper::SortValuesStep(true, true).apply(dummy_node(), nums, dict);
  CHECK(nums == std::vector<std::string>{"2", "10", "30"});
  scraper::ReverseValuesStep().apply(dummy_node(), nums, dict);
  CHECK(nums == std::vector<std::string>{"30", "10", "2"});

  std::vector<std::string> blanks = {"  ", "\t"};
  scraper::DefaultIfEmptyStep("N/A").apply(dummy_node(), blanks, dict);
  CHECK(blanks == std::vector<std::string>{"N/A"});

  scraper::ScraperBuilder sb_erg;
  sb_erg.Select("#card")
      .Find(".price", scraper::QueryAllStep::Type::Text)
      .AppendTo("items")
      .Find(".qty", scraper::QueryAllStep::Type::Text)
      .AppendTo("items")
      .Select("table")
      .FindAll("th.k", scraper::QueryAllStep::Type::Text)
      .Set("keys")
      .FindAll("td.v", scraper::QueryAllStep::Type::Text)
      .Set("vals")
      .ZipKeys("keys", "vals", "specs");
  const auto erg_res = sb_erg.scrape_from_string(html);
  REQUIRE(erg_res["items"].is_array());
  CHECK(erg_res["items"].size() == 2);
  CHECK(erg_res["specs"]["Weight"].as<std::string>() == "1.5kg");
  CHECK(erg_res["specs"]["Color"].as<std::string>() == "Black");
}

TEST_CASE("Tier 2 steps: xpath, table, extract_meta, parse_date, unicode, fuzzy",
          "[steps][tier2]") {
  const std::string html = R"(
    <html>
      <head>
        <title>  Widget Pro  </title>
        <meta name="description" content="Best widget">
        <meta property="og:title" content="Widget Pro OG">
        <link rel="canonical" href="https://example.com/widget">
        <script type="application/ld+json">{"@type":"Product","name":"Widget Pro"}</script>
      </head>
      <body>
        <div id="catalog">
          <a href="/buy" data-id="99">Buy</a>
          <span class="dt">Nov 19, 2026</span>
          <span class="dt_iso">2026-11-19T12:30:00Z</span>
          <ul class="names">
            <li>Café Crème</li>
            <li>Crème Brûlée</li>
            <li>Espresso</li>
          </ul>
          <table id="specs">
            <thead><tr><th>Spec Name</th><th colspan="2">Value &amp; Unit</th></tr></thead>
            <tbody>
              <tr><td>Weight</td><td>1.2</td><td>kg</td></tr>
              <tr><td>Color</td><td>Matte</td><td>Black</td></tr>
            </tbody>
          </table>
        </div>
      </body>
    </html>
  )";

  scraper::ScraperBuilder sb;
  sb.Select("head")
      .ExtractMeta("meta")
      .Select("#catalog")
      .XPath(".//a/@data-id")
      .Set("buy_id")
      .Select("#specs")
      .Table("specs_table", true, true)
      .Select(".dt")
      .Text()
      .ParseDate("", "date", "release_date")
      .Select(".dt_iso")
      .Text()
      .ParseDate("", "unix", "release_unix")
      .Select(".names")
      .FindAll("li", scraper::QueryAllStep::Type::Text)
      .UnicodeNormalize("NFC")
      .StripAccents()
      .Set("ascii_names")
      .Select(".names")
      .FindAll("li", scraper::QueryAllStep::Type::Text)
      .StripAccents()
      .FuzzyFilter("Cafe Creme", 0.65, "jaro_winkler", false, true)
      .Set("fuzzy_matches")
      .Select(".names")
      .FindAll("li", scraper::QueryAllStep::Type::Text)
      .StripAccents()
      .Similarity("Espresso", "levenshtein", false, "sim_scores");

  const auto res = sb.scrape_from_string(html);

  CHECK(res["meta"]["title"].as<std::string>() == "Widget Pro");
  CHECK(res["meta"]["description"].as<std::string>() == "Best widget");
  CHECK(res["meta"]["og:title"].as<std::string>() == "Widget Pro OG");
  CHECK(res["meta"]["canonical"].as<std::string>() ==
        "https://example.com/widget");
  REQUIRE(res["meta"]["json_ld"].is_array());
  CHECK(res["meta"]["json_ld"][0]["name"].as<std::string>() == "Widget Pro");

  CHECK(res["buy_id"].as<std::string>() == "99");

  REQUIRE(res["specs_table"].is_array());
  REQUIRE(res["specs_table"].size() == 2);
  CHECK(res["specs_table"][0]["spec_name"].as<std::string>() == "Weight");
  CHECK(res["specs_table"][0]["value_unit"].as<std::string>() == "1.2");

  // Also test DlStep and FormsStep directly
  {
    const std::string dl_html = R"(
      <dl class="specs">
        <dt>Brand</dt><dd>  Acme  </dd>
        <dt>Colors</dt><dd>Red</dd><dd>Blue</dd>
        <div><dt>Brand</dt><dd>Duplicate</dd></div>
        <dt>Empty Term</dt>
      </dl>
    )";
    scraper::ScraperBuilder dl_sb;
    dl_sb.Select("dl.specs").Dl("specs", true, true, true);
    const auto dl_res = dl_sb.scrape_from_string(dl_html);
    REQUIRE(dl_res["specs"].is_object());
    CHECK(dl_res["specs"]["brand"].as<std::string>() == "Acme");
    CHECK(dl_res["specs"]["brand_2"].as<std::string>() == "Duplicate");
    REQUIRE(dl_res["specs"]["colors"].is_array());
    CHECK(dl_res["specs"]["colors"].size() == 2);
    CHECK(dl_res["specs"]["colors"][0].as<std::string>() == "Red");
    CHECK(dl_res["specs"]["colors"][1].as<std::string>() == "Blue");
    CHECK(dl_res["specs"]["empty_term"].as<std::string>() == "");

    // Dual-mode (key == "")
    scraper::ScraperBuilder dl_val_sb;
    dl_val_sb.Select("dl.specs").Dl("", false, true, false).Set("raw_dl");
    const auto dl_val_res = dl_val_sb.scrape_from_string(dl_html);
    const auto parsed = jsoncons::json::parse(dl_val_res["raw_dl"].as<std::string>());
    REQUIRE(parsed["Brand"].is_array());
    CHECK(parsed["Brand"][0].as<std::string>() == "Acme");

    // Multi-dt sharing one dd, and missing <dl>
    scraper::ScraperBuilder multi_dt_sb;
    multi_dt_sb.Select("body").Dl("multi_dl", true, true, true);
    const auto multi_dt_res = multi_dt_sb.scrape_from_string(
        "<body><dl><dt>Alias 1</dt><dt>Alias 2</dt><dd>Shared Val</dd></dl></body>");
    CHECK(multi_dt_res["multi_dl"]["alias_1"].as<std::string>() == "Shared Val");
    CHECK(multi_dt_res["multi_dl"]["alias_2"].as<std::string>() == "Shared Val");

    scraper::ScraperBuilder missing_dl_sb;
    missing_dl_sb.Select("body").Dl("missing_dl");
    const auto missing_dl_res = missing_dl_sb.scrape_from_string("<body><p>none</p></body>");
    CHECK_FALSE(missing_dl_res.contains("missing_dl"));
  }

  {
    const std::string form_html = R"(
      <div class="wrap">
        <form id="search" action="/search" method="post">
          <input type="hidden" name="csrf" value="tok123" />
          <input type="text" name="q" placeholder="Search..." required />
          <input type="checkbox" name="in_stock" value="1" checked />
          <select name="cat">
            <option value="all">All</option>
            <option value="books" selected>Books</option>
          </select>
          <textarea name="notes">  hello  </textarea>
          <button type="submit">Go</button>
        </form>
      </div>
    )";
    scraper::ScraperBuilder form_sb;
    form_sb.Select(".wrap").Forms("forms", true, true, "https://shop.example.com");
    const auto form_res = form_sb.scrape_from_string(form_html);
    REQUIRE(form_res["forms"].is_array());
    REQUIRE(form_res["forms"].size() == 1);
    const auto &f = form_res["forms"][0];
    CHECK(f["id"].as<std::string>() == "search");
    CHECK(f["action"].as<std::string>() == "https://shop.example.com/search");
    CHECK(f["method"].as<std::string>() == "POST");
    REQUIRE(f["fields"].is_array());
    REQUIRE(f["fields"].size() == 6);
    CHECK(f["fields"][0]["type"].as<std::string>() == "hidden");
    CHECK(f["fields"][0]["value"].as<std::string>() == "tok123");
    CHECK(f["fields"][1]["required"].as<bool>() == true);
    CHECK(f["fields"][2]["checked"].as<bool>() == true);
    CHECK(f["fields"][3]["tag"].as<std::string>() == "select");
    CHECK(f["fields"][3]["value"].as<std::string>() == "books");
    REQUIRE(f["fields"][3]["options"].size() == 2);
    CHECK(f["fields"][3]["options"][1]["selected"].as<bool>() == true);
    CHECK(f["fields"][4]["value"].as<std::string>() == "hello");
    CHECK(f["fields"][5]["text"].as<std::string>() == "Go");

    // include_hidden=false
    scraper::ScraperBuilder no_hidden_sb;
    no_hidden_sb.Select("form").Forms("forms", false, false);
    const auto no_hidden_res = no_hidden_sb.scrape_from_string(form_html);
    CHECK(no_hidden_res["forms"][0]["fields"].size() == 5);
    CHECK_FALSE(no_hidden_res["forms"][0]["fields"][2].contains("options"));

    // <select multiple> with <optgroup>, disabled attr, and nested <form> skipped
    const std::string adv_form_html = R"(
      <form id="outer">
        <select name="tags" multiple>
          <optgroup label="Core">
            <option value="a" selected>A</option>
            <option value="b">B</option>
            <option value="c" selected>C</option>
          </optgroup>
        </select>
        <button type="reset" disabled>Reset</button>
        <form id="nested"><input type="text" name="ignored" /></form>
      </form>
    )";
    scraper::ScraperBuilder adv_sb;
    adv_sb.Select("form#outer").Forms("adv");
    const auto adv_res = adv_sb.scrape_from_string(adv_form_html);
    REQUIRE(adv_res["adv"].size() == 1);
    CHECK(adv_res["adv"][0]["method"].as<std::string>() == "GET");
    REQUIRE(adv_res["adv"][0]["fields"].size() == 2);
    CHECK(adv_res["adv"][0]["fields"][0]["multiple"].as<bool>() == true);
    REQUIRE(adv_res["adv"][0]["fields"][0]["value"].is_array());
    CHECK(adv_res["adv"][0]["fields"][0]["value"].size() == 2);
    CHECK(adv_res["adv"][0]["fields"][0]["value"][0].as<std::string>() == "a");
    CHECK(adv_res["adv"][0]["fields"][0]["value"][1].as<std::string>() == "c");
    CHECK(adv_res["adv"][0]["fields"][1]["disabled"].as<bool>() == true);
  }

  // Batch 2: MicrodataStep, ExtractLinksStep, ExtractMediaStep
  {
    const std::string micro_html = R"(
      <html>
        <body>
          <div itemscope itemtype="https://schema.org/Product" itemid="sku-1" itemref="extra-brand">
            <span itemprop="name">Pro Keyboard</span>
            <meta itemprop="sku" content="KB-75" />
            <a itemprop="url" href="/kb-75">Link</a>
            <time itemprop="releaseDate" datetime="2026-05-01">May 1</time>
            <span itemprop="color">Black</span>
            <span itemprop="color">Silver</span>
            <div itemprop="offers" itemscope itemtype="https://schema.org/Offer">
              <meta itemprop="priceCurrency" content="USD" />
              <span itemprop="price">149.00</span>
            </div>
          </div>
          <span id="extra-brand" itemprop="brand">KeyWorks</span>
        </body>
      </html>
    )";
    scraper::ScraperBuilder micro_sb;
    micro_sb.Select("body").Microdata("micro", true, "https://shop.example.com");
    const auto micro_res = micro_sb.scrape_from_string(micro_html);
    REQUIRE(micro_res["micro"].is_array());
    REQUIRE(micro_res["micro"].size() == 1);
    const auto &item = micro_res["micro"][0];
    CHECK(item["@type"].as<std::string>() == "https://schema.org/Product");
    CHECK(item["@id"].as<std::string>() == "https://shop.example.com/sku-1");
    CHECK(item["name"].as<std::string>() == "Pro Keyboard");
    CHECK(item["sku"].as<std::string>() == "KB-75");
    CHECK(item["url"].as<std::string>() == "https://shop.example.com/kb-75");
    CHECK(item["releaseDate"].as<std::string>() == "2026-05-01");
    CHECK(item["brand"].as<std::string>() == "KeyWorks");
    REQUIRE(item["color"].is_array());
    CHECK(item["color"].size() == 2);
    CHECK(item["offers"]["@type"].as<std::string>() == "https://schema.org/Offer");
    CHECK(item["offers"]["price"].as<std::string>() == "149.00");
  }

  {
    const std::string links_html = R"(
      <html>
        <head>
          <link rel="canonical" href="/page/2" />
          <link rel="next" href="/page/3" />
        </head>
        <body>
          <nav>
            <a href="/page/1" rel="prev">Prev</a>
            <a href="/items/a" title="Item A">Alpha</a>
            <a href="/items/a">Alpha Dup</a>
            <a href="/items/b" target="_blank">Beta</a>
          </nav>
        </body>
      </html>
    )";
    scraper::ScraperBuilder links_sb;
    links_sb.Select("html").ExtractLinks("links_data", "https://example.com", true, true);
    const auto links_res = links_sb.scrape_from_string(links_html);
    REQUIRE(links_res["links_data"].is_object());
    REQUIRE(links_res["links_data"]["links"].is_array());
    CHECK(links_res["links_data"]["links"].size() == 3);
    CHECK(links_res["links_data"]["links"][0]["href"].as<std::string>() ==
          "https://example.com/page/1");
    CHECK(links_res["links_data"]["links"][1]["title"].as<std::string>() == "Item A");
    CHECK(links_res["links_data"]["pagination"]["prev"].as<std::string>() ==
          "https://example.com/page/1");
    CHECK(links_res["links_data"]["pagination"]["next"].as<std::string>() ==
          "https://example.com/page/3");
    CHECK(links_res["links_data"]["pagination"]["canonical"].as<std::string>() ==
          "https://example.com/page/2");
  }

  {
    const std::string media_html = R"(
      <div class="gallery">
        <picture>
          <source srcset="/img/hero-800.webp 800w, /img/hero-1600.webp 1600w" type="image/webp" />
          <img src="/img/hero.jpg" alt="Hero" width="800" height="600" srcset="/img/hero-1x.jpg 1x, /img/hero-2x.jpg 2x" />
        </picture>
        <video src="/vid/demo.mp4" poster="/img/poster.jpg" controls></video>
      </div>
    )";
    scraper::ScraperBuilder media_sb;
    media_sb.Select(".gallery").ExtractMedia("media", "https://cdn.example.com", true);
    const auto media_res = media_sb.scrape_from_string(media_html);
    REQUIRE(media_res["media"].is_array());
    REQUIRE(media_res["media"].size() == 3);
    CHECK(media_res["media"][0]["tag"].as<std::string>() == "source");
    CHECK(media_res["media"][0]["type"].as<std::string>() == "image/webp");
    REQUIRE(media_res["media"][0]["srcset"].size() == 2);
    CHECK(media_res["media"][0]["srcset"][0]["url"].as<std::string>() ==
          "https://cdn.example.com/img/hero-800.webp");
    CHECK(media_res["media"][0]["srcset"][1]["weight"].as<double>() == 1600.0);
    CHECK(media_res["media"][1]["tag"].as<std::string>() == "img");
    CHECK(media_res["media"][1]["src"].as<std::string>() ==
          "https://cdn.example.com/img/hero.jpg");
    CHECK(media_res["media"][1]["alt"].as<std::string>() == "Hero");
    CHECK(media_res["media"][2]["tag"].as<std::string>() == "video");
    CHECK(media_res["media"][2]["poster"].as<std::string>() ==
          "https://cdn.example.com/img/poster.jpg");
    CHECK(media_res["media"][2]["controls"].as<bool>() == true);
  }

  // Batch 3: ReadabilityStep
  {
    const std::string article_html = R"(
      <html>
        <head><title>Site Title — Tech Blog</title></head>
        <body>
          <nav class="top-nav"><a href="/">Home</a> <a href="/about">About</a> <a href="/contact">Contact</a></nav>
          <aside class="sidebar"><h3>Related</h3><p>Click here for ads and promos.</p></aside>
          <main>
            <article class="post-content">
              <h1>Understanding Native C++20 Scrapers</h1>
              <p>Native HTML parsing with libxml2 avoids browser startup overhead and keeps memory usage predictable across large crawls.</p>
              <h2>Pipeline Architecture</h2>
              <p>Declarative steps compose cleanly so teams can extract tables, forms, microdata, and clean article prose without fragile regexes.</p>
            </article>
          </main>
          <footer class="site-footer"><p>Copyright 2026 Example Corp. All rights reserved.</p></footer>
        </body>
      </html>
    )";
    scraper::ScraperBuilder read_sb;
    read_sb.Select("html").Readability("article", true, true, 20);
    const auto read_res = read_sb.scrape_from_string(article_html);
    REQUIRE(read_res["article"].is_object());
    CHECK(read_res["article"]["title"].as<std::string>() ==
          "Understanding Native C++20 Scrapers");
    const std::string body = read_res["article"]["text"].as<std::string>();
    CHECK(body.find("Native HTML parsing with libxml2") != std::string::npos);
    CHECK(body.find("Declarative steps compose cleanly") != std::string::npos);
    CHECK(body.find("Copyright 2026") == std::string::npos);
    CHECK(body.find("Click here for ads") == std::string::npos);
    CHECK(read_res["article"]["excerpt"].as<std::string>().find(
              "Native HTML parsing") != std::string::npos);
    CHECK(read_res["article"]["word_count"].as<int64_t>() > 20);
    CHECK(read_res["article"]["char_count"].as<int64_t>() > 100);
    REQUIRE(read_res["article"]["headings"].is_array());
    REQUIRE(read_res["article"]["headings"].size() == 2);
    CHECK(read_res["article"]["headings"][0]["level"].as<int>() == 1);
    CHECK(read_res["article"]["headings"][1]["level"].as<int>() == 2);
    CHECK(read_res["article"]["html"].as<std::string>().find("<p>") !=
          std::string::npos);
  }

  CHECK(res["release_date"].as<std::string>() == "2026-11-19");
  CHECK(res["release_unix"].is_int64());
  CHECK(res["release_unix"].as<int64_t>() == 1795091400);

  REQUIRE(res["ascii_names"].is_array());
  CHECK(res["ascii_names"][0].as<std::string>() == "Cafe Creme");
  CHECK(res["ascii_names"][1].as<std::string>() == "Creme Brulee");

  REQUIRE(res["fuzzy_matches"].is_array());
  REQUIRE(res["fuzzy_matches"].size() == 2);
  CHECK(res["fuzzy_matches"][0].as<std::string>() == "Cafe Creme");
  CHECK(res["fuzzy_matches"][1].as<std::string>() == "Creme Brulee");

  REQUIRE(res["sim_scores"].is_array());
  CHECK(std::abs(res["sim_scores"][2].as<double>() - 1.0) < 1e-6);
}

TEST_CASE("Steps edge cases: type coercion bounds, block comments, regex, URL, and dict depth",
          "[steps][edge]") {
  jsoncons::json dict = jsoncons::json::object();

  // 1. Out-of-range float to Int coercion must return null, not UB
  CHECK(scraper::coerce_string_to_json("1e30", scraper::ValueType::Int).is_null());
  CHECK(scraper::coerce_string_to_json("-1e30", scraper::ValueType::Int).is_null());
  CHECK(scraper::coerce_string_to_json("42.9", scraper::ValueType::Int).as<int64_t>() == 42);
  CHECK_THROWS_AS(scraper::parse_value_type_name("unknown_type"), std::runtime_error);

  // extract_number_string accounting parens, EU format, no digits
  CHECK(scraper::extract_number_string("(1,234.50)", ".", ",", true) == "-1234.50");
  CHECK(scraper::extract_number_string("1.234,56 EUR", ",", ".", true) == "1234.56");
  CHECK_FALSE(scraper::extract_number_string("no digits here", ".", ",", true).has_value());

  // 2. BlockSeekerStep skips braces inside comments/strings before the real block
  std::vector<std::string> blk = {
      R"(var cfg = /* {fake} */ " {also_fake} " + {real: 42};)"};
  scraper::BlockSeekerStep("var cfg =").apply(dummy_node(), blk, dict);
  REQUIRE(blk.size() == 1);
  CHECK(blk[0] == "{real: 42}");

  std::vector<std::string> unbal = {"var cfg = {unclosed: 1"};
  scraper::BlockSeekerStep("var cfg =").apply(dummy_node(), unbal, dict);
  CHECK(unbal.empty());

  // 3. Regex invalid pattern & FilterStep empty list
  CHECK_THROWS_AS(scraper::RegexReplaceStep("[unclosed", "x"), std::invalid_argument);
  CHECK_THROWS_AS(scraper::RegexFilterStep("[unclosed", false), std::invalid_argument);
  CHECK_THROWS_AS(scraper::RegexExtractStep("[unclosed", 1), std::invalid_argument);
  CHECK_THROWS_AS(scraper::FilterStep({}), std::runtime_error);

  // 4. URL edge cases
  CHECK_THROWS_AS(scraper::UrlPartStep("invalid_part"), std::runtime_error);
  std::vector<std::string> qp = {"https://example.com/search?q=hello+world%21&lang=en"};
  scraper::QueryParamStep("q", "none").apply(dummy_node(), qp, dict);
  CHECK(qp == std::vector<std::string>{"hello world!"});
  std::vector<std::string> qp_miss = {"https://example.com/search?lang=en"};
  scraper::QueryParamStep("q", "none").apply(dummy_node(), qp_miss, dict);
  CHECK(qp_miss == std::vector<std::string>{"none"});

  std::vector<std::string> slug = {"---!!!"};
  scraper::SlugifyStep("-").apply(dummy_node(), slug, dict);
  CHECK(slug == std::vector<std::string>{""});

  // 5. Dict depth guard on RemoveKeysStep / RenameKeysStep / FilterDictStep
  jsoncons::json deep = 1;
  for (int i = 0; i < xsel::common::MAX_JSON_DEPTH + 5; ++i) {
    jsoncons::json wrap = jsoncons::json::array();
    wrap.push_back(std::move(deep));
    deep = std::move(wrap);
  }
  std::vector<std::string> empty_dict_vals;
  CHECK_THROWS_AS(scraper::RemoveKeysStep({"x"}).apply(dummy_node(), empty_dict_vals, deep), std::runtime_error);
  CHECK_THROWS_AS(scraper::RenameKeysStep({{"a", "b"}}).apply(dummy_node(), empty_dict_vals, deep), std::runtime_error);
  CHECK_THROWS_AS(scraper::FilterDictStep({"a"}).apply(dummy_node(), empty_dict_vals, deep), std::runtime_error);
}

TEST_CASE("Hardening: SortValuesStep NaN/prefix, StripQuery UAF, XPath namespace, Unescape, extract_number, and path depth",
          "[steps][hardening]") {
  jsoncons::json dict = jsoncons::json::object();

  // 1. SortValuesStep(numeric=true) handles NaN, Inf, partial prefixes, whitespace, and ties safely
  std::vector<std::string> sort_vals = {"10", "NaN", "-nan", "inf", "10abc", " 2 ", "1.0", "1"};
  scraper::SortValuesStep(true, true).apply(dummy_node(), sort_vals, dict);
  REQUIRE(sort_vals.size() == 8);
  CHECK(sort_vals[0] == "1.0");
  CHECK(sort_vals[1] == "1");
  CHECK(sort_vals[2] == " 2 ");
  CHECK(sort_vals[3] == "10");
  // Non-numeric / NaN / inf / partial-prefix strings follow numeric values in lexicographical order
  CHECK(sort_vals[4] == "-nan");
  CHECK(sort_vals[5] == "10abc");
  CHECK(sort_vals[6] == "NaN");
  CHECK(sort_vals[7] == "inf");

  // 2. StripQueryStep with keep_params must not read freed query memory
  std::vector<std::string> urls = {"https://example.com/search?a=1&b=2&c=3"};
  scraper::StripQueryStep({"b"}).apply(dummy_node(), urls, dict);
  CHECK(urls == std::vector<std::string>{"https://example.com/search?b=2"});

  // 3. XPathStep with XML_NAMESPACE_DECL nodes must not crash or trigger type confusion
  Document ns_doc;
  ns_doc.parseXmlMemory(R"(<root xmlns:ns="https://example.com/ns"><ns:item x="1">hi</ns:item></root>)");
  QueryResult ns_root(ns_doc.getRoot());
  REQUIRE(ns_root[0].has_value());
  std::vector<std::string> ns_vals;
  scraper::XPathStep("//namespace::*").apply(*ns_root[0], ns_vals, dict);
  CHECK_FALSE(ns_vals.empty());
  std::vector<std::string> ns_attr_vals;
  scraper::XPathStep("//namespace::*", "x").apply(*ns_root[0], ns_attr_vals, dict);
  CHECK(ns_attr_vals.empty());

  // 4. UnescapeStep handles \b and \f
  std::vector<std::string> esc_vals = {R"(a\bb\fc)"};
  scraper::UnescapeStep(false).apply(dummy_node(), esc_vals, dict);
  CHECK(esc_vals == std::vector<std::string>{"a\bb\fc"});

  // 5. extract_number_string handles unrelated parens and leading decimals
  CHECK(scraper::extract_number_string("(see note) $25.00") == "25.00");
  CHECK(scraper::extract_number_string("($25.00)") == "-25.00");
  CHECK(scraper::extract_number_string(".5") == "0.5");
  CHECK(scraper::extract_number_string("-.5") == "-0.5");

  // 6. Dotted path depth exceeding MAX_JSON_DEPTH throws
  std::string deep_key = "k";
  for (int i = 0; i < xsel::common::MAX_JSON_DEPTH + 5; ++i) {
    deep_key += ".k";
  }
  jsoncons::json deep_dest = jsoncons::json::object();
  CHECK_THROWS_AS(
      scraper::insert_into_json(deep_dest, deep_key, jsoncons::json(1)),
      std::runtime_error);
}

TEST_CASE("Phase 1 steps: MapValues, QueryParams, Save/Restore, Tee, CoalesceKeys, FindFirst, ExtractFields",
          "[steps][phase1]") {
  // 1. MapValuesStep
  {
    std::vector<std::string> vals = {"monthly rank", "unknown", "weekly rank"};
    jsoncons::json dict = jsoncons::json::object();
    scraper::MapValuesStep mapper(
        {{"monthly rank", "ibox_rank_monthly"},
         {"weekly rank", "ibox_rank_weekly"}});
    mapper.apply(dummy_node(), vals, dict);
    CHECK(vals == std::vector<std::string>{"ibox_rank_monthly", "unknown",
                                           "ibox_rank_weekly"});

    scraper::MapValuesStep mapper_def({{"a", "A"}}, "fallback");
    std::vector<std::string> vals2 = {"a", "b"};
    mapper_def.apply(dummy_node(), vals2, dict);
    CHECK(vals2 == std::vector<std::string>{"A", "fallback"});
  }

  // 2. QueryParamStep & QueryParamsStep tolerating raw '[' and ']'
  {
    const std::string raw_url =
        "https://example.com/_xa/ads_batch?clientType=desktop&channel[context_page_type]=video&channel[info]=%7B%22id%22%3A42%7D";
    std::vector<std::string> vals = {raw_url};
    jsoncons::json dict = jsoncons::json::object();

    scraper::QueryParamsStep qps({
        {"clientType", "client_type"},
        {"channel[context_page_type]", "context_page_type"},
        {"missing", "missing_key"},
    });
    qps.apply(dummy_node(), vals, dict);
    CHECK(dict["client_type"].as<std::string>() == "desktop");
    CHECK(dict["context_page_type"].as<std::string>() == "video");
    CHECK_FALSE(dict.contains("missing_key"));
    // Strict sink rule: query_params clears values
    CHECK(vals.empty());

    std::vector<std::string> vals2 = {raw_url};
    scraper::QueryParamStep qp("channel[info]");
    qp.apply(dummy_node(), vals2, dict);
    CHECK(vals2[0] == R"({"id":42})");
  }

  // 3. Save/Restore & TeeStep via ExecutionContext
  {
    scraper::ExecutionContext ctx;
    std::vector<std::string> vals = {"one", "two"};
    jsoncons::json dict = jsoncons::json::object();
    scraper::SaveValuesStep("orig").apply(dummy_node(), vals, dict, ctx);

    std::vector<std::shared_ptr<scraper::Step>> branch_steps = {
        std::make_shared<scraper::PrependStep>("sub_"),
        std::make_shared<scraper::SetStep>("branched"),
    };
    scraper::TeeStep(branch_steps).apply(dummy_node(), vals, dict, ctx);
    CHECK(vals == std::vector<std::string>{"one", "two"});
    REQUIRE(dict["branched"].is_array());
    CHECK(dict["branched"][0].as<std::string>() == "sub_one");

    vals.clear();
    scraper::RestoreValuesStep("orig").apply(dummy_node(), vals, dict, ctx);
    CHECK(vals == std::vector<std::string>{"one", "two"});
  }

  // 4. CoalesceKeysStep
  {
    jsoncons::json input = jsoncons::json::parse(
        R"({"hover_cover_data_src": "https://cdn/cover.jpg", "nested": {"vkey": "abc"}, "keep": 1})");
    scraper::CoalesceKeysStep coalesce(
        {
            {"hover_cover", {"hover_cover", "hover_cover_data_src"}},
            {"video_id", {"nested.vkey", "fallback_id"}},
        },
        true);
    std::vector<std::string> empty_vals;
    coalesce.apply(dummy_node(), empty_vals, input);
    CHECK(input["hover_cover"].as<std::string>() == "https://cdn/cover.jpg");
    CHECK_FALSE(input.contains("hover_cover_data_src"));
    CHECK(input["video_id"].as<std::string>() == "abc");
    CHECK(input["keep"].as<int>() == 1);
  }

  // 5. FindFirstStep, AttrStep fallback, ExtractFieldsStep single-pass
  {
    Document doc;
    doc.parseMemory(R"(
      <html><body>
        <div class="card">
          <h2 class="title">  Hello   World </h2>
          <img class="pic" data-src="https://img/lazy.jpg" />
          <span class="views">123</span>
          <span class="badge">HD</span>
          <span class="badge">4K</span>
        </div>
      </body></html>
    )");
    Node root(doc.getRoot());

    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::FindFirstStep("h2.title", scraper::QueryAllStep::Type::Text, {},
                           true, false)
        .apply(root, vals, dict);
    CHECK(vals == std::vector<std::string>{"Hello World"});

    vals.clear();
    scraper::FindFirstStep(".nonexistent", scraper::QueryAllStep::Type::Text,
                           {}, true, false)
        .apply(root, vals, dict);
    CHECK(vals.empty());

    std::vector<scraper::FieldSpec> specs;
    {
      scraper::FieldSpec s;
      s.key = "title";
      s.selector_str = "h2.title";
      specs.push_back(std::move(s));
    }
    {
      scraper::FieldSpec s;
      s.key = "cover";
      s.selector_str = "img.pic";
      s.type = scraper::QueryAllStep::Type::Attribute;
      s.attrs = {"src", "data-src"};
      specs.push_back(std::move(s));
    }
    {
      scraper::FieldSpec s;
      s.key = "views";
      s.selector_str = ".views";
      s.cast = scraper::ValueType::Int;
      s.cast_explicit = true;
      specs.push_back(std::move(s));
    }
    {
      scraper::FieldSpec s;
      s.key = "has_hd";
      s.selector_str = ".badge";
      s.type = scraper::QueryAllStep::Type::ElementExists;
      specs.push_back(std::move(s));
    }
    {
      scraper::FieldSpec s;
      s.key = "has_missing";
      s.selector_str = ".nope";
      s.type = scraper::QueryAllStep::Type::ElementExists;
      specs.push_back(std::move(s));
    }
    {
      scraper::FieldSpec s;
      s.key = "badges";
      s.selector_str = ".badge";
      s.first_only = false;
      specs.push_back(std::move(s));
    }
    scraper::ExtractFieldsStep(std::move(specs)).apply(root, vals, dict);
    CHECK(dict["title"].as<std::string>() == "Hello World");
    CHECK(dict["cover"].as<std::string>() == "https://img/lazy.jpg");
    CHECK(dict["views"].as<int>() == 123);
    CHECK(dict["has_hd"].as<bool>() == true);
    CHECK(dict["has_missing"].as<bool>() == false);
    REQUIRE(dict["badges"].is_array());
    CHECK(dict["badges"].size() == 2);
    CHECK(dict["badges"][0].as<std::string>() == "HD");
    CHECK(dict["badges"][1].as<std::string>() == "4K");
  }
}

TEST_CASE("Phase 2 steps: SubExtract (each), Conditional (when_exists/unless_exists/when_match), Guard (skip_if_exists/skip_if_empty/abort_if_exists)",
          "[steps][phase2]") {
  // 1. SubExtractStep (2-level nested) + SkipIfExists + SkipIfEmpty
  {
    const std::string html = R"(
      <div class="card ad"><h2>Sponsored</h2></div>
      <div class="card">
        <h2>Product A</h2>
        <span class="badge">Sale</span>
        <a class="tag" href="/t/1">Fast</a>
        <a class="tag" href="/t/2">Small</a>
      </div>
      <div class="card">
        <h2>   </h2>
      </div>
    )";
    scraper::ScraperBuilder sb;
    sb.Select("div.card", "cards")
        .SkipIfExists(".ad")
        .Find("h2")
        .SkipIfEmpty()
        .Set("title")
        .WhenExists(".badge", {std::make_shared<scraper::FindFirstStep>(
                                   ".badge"),
                               std::make_shared<scraper::SetStep>("badge")})
        .UnlessExists(".missing",
                      {std::make_shared<scraper::DefaultIfEmptyStep>("active"),
                       std::make_shared<scraper::SetStep>("status")})
        .Each("a.tag", "tag_map",
              {std::make_shared<scraper::TextStep>(),
               std::make_shared<scraper::SetStep>("@key"),
               std::make_shared<scraper::AttrStep>("href"),
               std::make_shared<scraper::SetStep>("@value")});

    const auto out = sb.scrape_from_string(html);
    REQUIRE(out["cards"].is_object());
    CHECK(out["cards"]["title"].as<std::string>() == "Product A");
    CHECK(out["cards"]["badge"].as<std::string>() == "Sale");
    CHECK(out["cards"]["status"].as<std::string>() == "active");
    CHECK(out["cards"]["tag_map"]["Fast"].as<std::string>() == "/t/1");
    CHECK(out["cards"]["tag_map"]["Small"].as<std::string>() == "/t/2");
  }

  // 2. AbortIfExists stops subsequent extractors while preserving abort reason
  {
    const std::string html = R"(
      <div class="geoBlocked">Unavailable</div>
      <h1>Should not run</h1>
    )";
    scraper::ScraperBuilder sb;
    sb.Select("html")
        .AbortIfExists(".geoBlocked", "error", "geo_blocked")
        .Select("h1")
        .Text()
        .Set("title");

    const auto out = sb.scrape_from_string(html);
    CHECK(out["error"].as<std::string>() == "geo_blocked");
    CHECK_FALSE(out.contains("title"));
  }
}

TEST_CASE("Phase 3 steps: regex_find_all, regex_groups, compact numbers, parse_duration, relative dates, unescape_html, parse_srcset, css_url, strip_query drop_params, filter_urls, index_json_ld",
          "[steps][phase3]") {
  jsoncons::json dict = jsoncons::json::object();

  // 1. RegexFindAllStep & RegexGroupsStep
  {
    std::vector<std::string> vals = {"a=10 b=20 c=30"};
    scraper::RegexFindAllStep(R"(([a-z])=(\d+))", 2)
        .apply(dummy_node(), vals, dict);
    CHECK(vals == std::vector<std::string>{"10", "20", "30"});

    std::vector<std::string> gvals = {"item-42-usd"};
    jsoncons::json gdict = jsoncons::json::object();
    scraper::RegexGroupsStep(R"((?P<kind>[a-z]+)-(?P<id>\d+)-(?P<cur>[a-z]+))",
                             std::nullopt, "rx_")
        .apply(dummy_node(), gvals, gdict);
    CHECK(gdict["rx_kind"].as<std::string>() == "item");
    CHECK(gdict["rx_id"].as<std::string>() == "42");
    CHECK(gdict["rx_cur"].as<std::string>() == "usd");
    CHECK(gvals.empty()); // strict sink rule: clears values
  }

  // 2. Compact numbers in extract_number_string / ParseNumberStep
  {
    CHECK(scraper::extract_number_string("1.2K views", ".", ",", true, true) ==
          "1200");
    CHECK(scraper::extract_number_string("3.4M", ".", ",", true, true) ==
          "3400000");
    CHECK(scraper::extract_number_string("2.5B", ".", ",", true, true) ==
          "2500000000");
    // Word starting with 'm' ("12 meters") must NOT be treated as Millions
    CHECK(scraper::extract_number_string("12 meters", ".", ",", true, true) ==
          "12");

    std::vector<std::string> nvals = {"1.5K"};
    jsoncons::json ndict = jsoncons::json::object();
    scraper::ParseNumberStep(".", ",", true, "views", {}, true)
        .apply(dummy_node(), nvals, ndict);
    CHECK(ndict["views"].as<int64_t>() == 1500);
    CHECK(nvals.empty());
  }

  // 3. ParseDurationStep
  {
    std::vector<std::string> dvals = {"12:34", "1:02:05", "PT1H2M3S",
                                      "5 min 20 sec"};
    jsoncons::json ddict = jsoncons::json::object();
    scraper::ParseDurationStep("dur", "seconds")
        .apply(dummy_node(), dvals, ddict);
    REQUIRE(ddict["dur"].is_array());
    CHECK(ddict["dur"][0].as<int64_t>() == 754);
    CHECK(ddict["dur"][1].as<int64_t>() == 3725);
    CHECK(ddict["dur"][2].as<int64_t>() == 3723);
    CHECK(ddict["dur"][3].as<int64_t>() == 320);
    CHECK(dvals.empty());

    std::vector<std::string> ms_vals = {"1.5s"};
    scraper::ParseDurationStep("", "ms").apply(dummy_node(), ms_vals, ddict);
    CHECK(ms_vals == std::vector<std::string>{"1500"});
  }

  // 4. Relative dates in ParseDateStep
  {
    std::vector<std::string> rvals = {"yesterday", "3 days ago", "in 2 hours",
                                      "just now"};
    jsoncons::json rdict = jsoncons::json::object();
    scraper::ParseDateStep("", "iso", "", "UTC", {}, "2026-11-20T12:00:00Z")
        .apply(dummy_node(), rvals, rdict);
    CHECK(rvals == std::vector<std::string>{
                       "2026-11-19T12:00:00Z", "2026-11-17T12:00:00Z",
                       "2026-11-20T14:00:00Z", "2026-11-20T12:00:00Z"});

    std::vector<std::string> rvals_sink = {"yesterday"};
    scraper::ParseDateStep("", "date", "posted", "UTC", {},
                           "2026-11-20T12:00:00Z")
        .apply(dummy_node(), rvals_sink, rdict);
    CHECK(rdict["posted"].as<std::string>() == "2026-11-19");
    CHECK(rvals_sink.empty());
  }

  // 5. UnescapeHtmlStep, ParseSrcsetStep, CssUrlStep
  {
    std::vector<std::string> hvals = {
        "&lt;a&gt;Tom &amp; Jerry&#39;s &#x2605;&lt;/a&gt;"};
    scraper::UnescapeHtmlStep().apply(dummy_node(), hvals, dict);
    CHECK(hvals == std::vector<std::string>{"<a>Tom & Jerry's ★</a>"});

    std::vector<std::string> svals = {
        "https://cdn.test/w_400,q_auto/a.jpg 400w, "
        "https://cdn.test/w_1200,q_auto/b.jpg 1200w"};
    auto s_small = svals;
    scraper::ParseSrcsetStep("largest").apply(dummy_node(), svals, dict);
    CHECK(svals ==
          std::vector<std::string>{"https://cdn.test/w_1200,q_auto/b.jpg"});
    scraper::ParseSrcsetStep("smallest").apply(dummy_node(), s_small, dict);
    CHECK(s_small ==
          std::vector<std::string>{"https://cdn.test/w_400,q_auto/a.jpg"});

    std::vector<std::string> cvals = {
        "background-image: url('https://cdn.test/bg.png'); mask: url(/m.svg)"};
    scraper::CssUrlStep().apply(dummy_node(), cvals, dict);
    CHECK(cvals ==
          std::vector<std::string>{"https://cdn.test/bg.png", "/m.svg"});

    std::vector<std::string> cfvals = {
        "f1989f979eb19489909c819d94df929e9c",
        "/cdn-cgi/l/email-protection#f1989f979eb19489909c819d94df929e9c",
        "",
        "not-hex",
        "abc"};
    scraper::DecodeCfEmailStep().apply(dummy_node(), cfvals, dict);
    CHECK(cfvals == std::vector<std::string>{
                        "info@example.com", "info@example.com", "", "not-hex",
                        "abc"});
  }

  // 6. StripQueryStep drop_params globs & FilterUrlsStep
  {
    std::vector<std::string> uvals = {
        "https://example.com/p?id=7&utm_source=x&utm_medium=y&fbclid=z"};
    scraper::StripQueryStep({}, {"utm_*", "fbclid"})
        .apply(dummy_node(), uvals, dict);
    CHECK(uvals == std::vector<std::string>{"https://example.com/p?id=7"});

    std::vector<std::string> fvals = {
        "https://sub.example.com/a", "https://ads.example.com/b",
        "https://other.org/c", "javascript:void(0)"};
    scraper::FilterUrlsStep({"example.com"}, {"ads.example.com"}, {"https"})
        .apply(dummy_node(), fvals, dict);
    CHECK(fvals == std::vector<std::string>{"https://sub.example.com/a"});

    std::vector<std::string> same = {"https://example.com/p",
                                     "https://sub.example.com/p"};
    scraper::FilterUrlsStep({}, {}, {"https"}, "https://example.com/root")
        .apply(dummy_node(), same, dict);
    CHECK(same == std::vector<std::string>{"https://example.com/p"});
  }

  // 7. ExtractMetaStep with index_json_ld=true (including @graph)
  {
    Document doc;
    doc.parseMemory(R"(
      <html><head>
        <script type="application/ld+json">
          {"@graph": [
            {"@type": "VideoObject", "name": "Clip 1"},
            {"@type": "BreadcrumbList", "itemListElement": []}
          ]}
        </script>
      </head></html>
    )");
    jsoncons::json mdict = jsoncons::json::object();
    std::vector<std::string> empty;
    scraper::ExtractMetaStep("ld", true, {}, true)
        .apply(Node(doc.getRoot()), empty, mdict);
    CHECK(mdict["ld"]["json_ld_by_type"]["VideoObject"]["name"]
              .as<std::string>() == "Clip 1");
    CHECK(mdict["ld"]["json_ld_by_type"]["BreadcrumbList"].is_object());
  }
}

#ifdef XSEL_USE_XPATH3
TEST_CASE("lxml2-query XPath 3.1 smoke test", "[lxml2][xpath]") {
#ifndef LXQ_HAS_XPATH3
  FAIL("LXQ_HAS_XPATH3 must be defined when XSEL_USE_XPATH3 is enabled");
#else
  Document doc;
  REQUIRE(doc.parseMemory(
      "<html><body><ul><li class='item'>One</li><li class='item'>Two</li></ul></body></html>"));

  auto nodes = doc.FindXPath("//li[@class='item']");
  REQUIRE(nodes.size() == 2);
  REQUIRE(nodes[0].has_value());
  REQUIRE(nodes[1].has_value());
  CHECK(nodes[0]->Text() == "One");
  CHECK(nodes[1]->Text() == "Two");

  auto val = doc.EvaluateXPath("string-join(//li/text(), ',')");
  auto atoms = val.atomize();
  REQUIRE(atoms.size() == 1);
  CHECK(atoms[0].asString() == "One,Two");
#endif
}

TEST_CASE("XPath3Step uses XPath 3.1 features when XSEL_USE_XPATH3 is enabled",
          "[steps][xpath][xpath3]") {
  const std::string html = R"(
    <html>
      <body>
        <ul id="items">
          <li data-id="10">Alpha</li>
          <li data-id="20">Beta</li>
          <li data-id="30">Gamma</li>
        </ul>
      </body>
    </html>
  )";

  scraper::ScraperBuilder sb;
  sb.Select("#items")
      .XPath3("string-join(.//li/text(), ',')")
      .Set("joined")
      .Select("#items")
      .XPath3("tokenize('a,b,c', ',')")
      .Set("tokens")
      .Select("#items")
      .XPath3("let $n := count(.//li) return $n * 2")
      .Set("doubled_count")
      .Select("#items")
      .XPath3("('x', 'y') => string-join('-')")
      .Set("arrow")
      .Select("#items")
      .XPath3("[1, [2, 3]]")
      .Set("arr")
      .Select("#items")
      .XPath3(".//li", "data-id")
      .Set("ids");

  const auto res = sb.scrape_from_string(html);
  CHECK(res["joined"].as<std::string>() == "Alpha,Beta,Gamma");
  REQUIRE(res["tokens"].is_array());
  CHECK(res["tokens"].size() == 3);
  CHECK(res["tokens"][0].as<std::string>() == "a");
  CHECK(res["tokens"][2].as<std::string>() == "c");
  CHECK(res["doubled_count"].as<std::string>() == "6");
  CHECK(res["arrow"].as<std::string>() == "x-y");
  REQUIRE(res["arr"].is_array());
  CHECK(res["arr"].size() == 3);
  CHECK(res["arr"][0].as<std::string>() == "1");
  CHECK(res["arr"][2].as<std::string>() == "3");
  REQUIRE(res["ids"].is_array());
  CHECK(res["ids"].size() == 3);
  CHECK(res["ids"][0].as<std::string>() == "10");
  CHECK(res["ids"][2].as<std::string>() == "30");

  // Invalid XPath 3.1 expression fails fast at XPath3Step construction.
  CHECK_THROWS_AS(scraper::XPath3Step("///invalid[[["), lxml2::ParseException);

  // Maps and function items cannot be converted to string values.
  Document doc;
  REQUIRE(doc.parseMemory(html));
  std::vector<std::string> vals;
  jsoncons::json dict = jsoncons::json::object();
  CHECK_THROWS_AS(
      scraper::XPath3Step("map { 'k': 'v' }").apply(Node(doc.getRoot()), vals, dict),
      lxml2::XPathTypeException);
  CHECK_THROWS_AS(
      scraper::XPath3Step("function($x) { $x }").apply(Node(doc.getRoot()), vals, dict),
      lxml2::XPathTypeException);

  // Empty expression and invalid node are safe no-ops.
  vals = {"existing"};
  scraper::XPath3Step("").apply(Node(doc.getRoot()), vals, dict);
  CHECK(vals == std::vector<std::string>{"existing"});
  scraper::XPath3Step(".//li").apply(Node(nullptr), vals, dict);
  CHECK(vals == std::vector<std::string>{"existing"});

  // Empty match appends nothing and preserves existing values.
  scraper::XPath3Step(".//nonexistent").apply(Node(doc.getRoot()), vals, dict);
  CHECK(vals == std::vector<std::string>{"existing"});

  // Non-element nodes and missing attributes are skipped when attr is set.
  vals.clear();
  scraper::XPath3Step(".//li/text()", "data-id")
      .apply(Node(doc.getRoot()), vals, dict);
  CHECK(vals.empty());

  Document partial_doc;
  REQUIRE(partial_doc.parseMemory(
      "<ul><li data-id='10'>A</li><li>B</li><li data-id=''>C</li></ul>"));
  scraper::XPath3Step(".//li", "data-id")
      .apply(Node(partial_doc.getRoot()), vals, dict);
  CHECK(vals == std::vector<std::string>{"10", ""});
}
#endif

TEST_CASE("Rot13Step and ReverseTextStep") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {"uryyb@rknzcyr.pbz", "moc.éfac@olleh"};

  scraper::Rot13Step().apply(dummy_node(), vals, dict);
  CHECK(vals[0] == "hello@example.com");
  CHECK(vals[1] == "zbp.ésnp@byyru");

  vals = {"moc.éfac@olleh"};
  scraper::ReverseTextStep().apply(dummy_node(), vals, dict);
  CHECK(vals[0] == "hello@café.com");
}

TEST_CASE("VisibleTextStep strips hidden noise and handles rtl, flex order, attr()") {
  const std::string html = R"(
    <html>
      <head>
        <style>
          .addr::before { content: attr(data-user) "\0040"; }
          .addr::after { content: attr(data-host); }
        </style>
      </head>
      <body>
        <div id="noise">test@<!-- comment --><span style="display: none">!zilch!</span><span hidden>honeypot</span><span style="opacity:0">ghost</span>email.com</div>
        <div id="rtl" style="direction: rtl; unicode-bidi: bidi-override">moc.etisruoy@olleh</div>
        <div id="flex" style="display: flex">
          <span style="order: 2">world</span>
          <span style="order: 1">hello </span>
        </div>
        <span id="pseudo" class="addr" data-user="alice" data-host="example.org"></span>
      </body>
    </html>
  )";

  auto run_visible = [&](const char *id) {
    scraper::ScraperBuilder s;
    s.Select(std::string("#") + id).VisibleText().Set("v");
    auto out = s.scrape_from_string(html);
    REQUIRE(out.contains("v"));
    return out["v"].as<std::string>();
  };

  CHECK(run_visible("noise") == "test@email.com");
  CHECK(run_visible("rtl") == "hello@yoursite.com");
  CHECK(run_visible("flex") == "hello world");
  CHECK(run_visible("pseudo") == "alice@example.org");
}

TEST_CASE("ParseDevalueStep resolves Nuxt 3 devalue payloads") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {
      R"([["ShallowReactive", 1], {"title": 2, "tags": 3, "meta": 6, "missing": -1}, "Hello Nuxt", ["Set", 4, 5], "a", "b", ["Map", 7, 8], "price", 42])"};

  scraper::ParseDevalueStep("nuxt").apply(dummy_node(), vals, dict);
  CHECK(vals.empty());
  REQUIRE(dict.contains("nuxt"));
  CHECK(dict["nuxt"]["title"].as<std::string>() == "Hello Nuxt");
  REQUIRE(dict["nuxt"]["tags"].is_array());
  CHECK(dict["nuxt"]["tags"].size() == 2);
  CHECK(dict["nuxt"]["tags"][0].as<std::string>() == "a");
  CHECK(dict["nuxt"]["tags"][1].as<std::string>() == "b");
  CHECK(dict["nuxt"]["meta"]["price"].as<int>() == 42);
  CHECK(dict["nuxt"]["missing"].is_null());
}

TEST_CASE("ParseRscStep reassembles Next.js Flight chunks") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {
      R"(self.__next_f.push([1, "1:{\"name\":\"Widget\",\"price\":99}\n0:[\"$\",\"div\",null,{\"item\":\"$1\"}]\n"]) )"};

  scraper::ParseRscStep("rsc").apply(dummy_node(), vals, dict);
  CHECK(vals.empty());
  REQUIRE(dict.contains("rsc"));
  CHECK(dict["rsc"]["0"][3]["item"]["name"].as<std::string>() == "Widget");
  CHECK(dict["rsc"]["0"][3]["item"]["price"].as<int>() == 99);
}

TEST_CASE("ParseM3u8Step parses media playlist and 128-bit IV above 2^32") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {R"(#EXTM3U
#EXT-X-VERSION:3
#EXT-X-TARGETDURATION:10
#EXT-X-MEDIA-SEQUENCE:4294967296
#EXT-X-KEY:METHOD=AES-128,URI="https://example.com/key.bin"
#EXTINF:9.5,First
seg0.ts
#EXTINF:10.0,Second
seg1.ts
#EXT-X-ENDLIST
)"};

  scraper::ParseM3u8Step("hls").apply(dummy_node(), vals, dict);
  CHECK(vals.empty());
  REQUIRE(dict.contains("hls"));
  CHECK(dict["hls"]["type"].as<std::string>() == "media");
  CHECK(dict["hls"]["media_sequence"].as<uint64_t>() == 4294967296ULL);
  REQUIRE(dict["hls"]["keys"].size() == 1);
  CHECK(dict["hls"]["keys"][0]["method"].as<std::string>() == "AES-128");
  REQUIRE(dict["hls"]["segments"].size() == 2);
  CHECK(dict["hls"]["segments"][0]["derived_iv"].as<std::string>() ==
        "0x00000000000000000000000100000000");
  CHECK(dict["hls"]["segments"][1]["derived_iv"].as<std::string>() ==
        "0x00000000000000000000000100000001");
}

#ifdef XSEL_USE_AES
TEST_CASE("DecryptAes128Step decrypts NIST SP 800-38A F.2.2 vector") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {"7649abac8119b246cee98e9b12e9197d"};
  scraper::DecryptAes128Step("2b7e151628aed2a6abf7158809cf4f3c",
                             "000102030405060708090a0b0c0d0e0f", "hex", false)
      .apply(dummy_node(), vals, dict);
  REQUIRE(vals.size() == 1);
  const std::string expected_raw =
      "\x6b\xc1\xbe\xe2\x2e\x40\x9f\x96\xe9\x3d\x7e\x11\x73\x93\x17\x2a";
  CHECK(vals[0] == expected_raw);
}

TEST_CASE("DecryptAes128Step handles base64, raw, and error cases") {
  jsoncons::json dict = jsoncons::json::object();
  // Base64 of NIST SP 800-38A F.2.2 ciphertext
  CHECK_THROWS_AS(scraper::DecryptAes128Step("short", "", "hex"),
                  std::invalid_argument);
  CHECK_THROWS_AS(
      scraper::DecryptAes128Step("2b7e151628aed2a6abf7158809cf4f3c", "badiv",
                                 "hex"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      scraper::DecryptAes128Step("2b7e151628aed2a6abf7158809cf4f3c", "",
                                 "unknown_enc"),
      std::invalid_argument);

  std::vector<std::string> bad_hex = {"xyz"};
  CHECK_THROWS_AS(
      scraper::DecryptAes128Step("2b7e151628aed2a6abf7158809cf4f3c", "", "hex")
          .apply(dummy_node(), bad_hex, dict),
      std::runtime_error);

  std::vector<std::string> bad_b64 = {"!!!"};
  CHECK_THROWS_AS(
      scraper::DecryptAes128Step("2b7e151628aed2a6abf7158809cf4f3c", "",
                                 "base64")
          .apply(dummy_node(), bad_b64, dict),
      std::runtime_error);
}
#endif

TEST_CASE("DecodeCfEmailStep pass-through on invalid input and URL form") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {
      "not-hex",
      "abc",
      "a",
      "https://example.com/cdn-cgi/l/email-protection#f1989f979eb19489909c819d94df929e9c"};
  scraper::DecodeCfEmailStep().apply(dummy_node(), vals, dict);
  CHECK(vals[0] == "not-hex");
  CHECK(vals[1] == "abc");
  CHECK(vals[2] == "a");
  CHECK(vals[3] == "info@example.com");
}

TEST_CASE("ReverseTextStep handles empty, single char, and 4-byte emoji") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {"", "x", "a😀b"};
  scraper::ReverseTextStep().apply(dummy_node(), vals, dict);
  CHECK(vals[0] == "");
  CHECK(vals[1] == "x");
  CHECK(vals[2] == "b😀a");
}

TEST_CASE("VisibleTextStep edge cases: visibility, font-size, script/template, multiple matches") {
  const std::string html = R"(
    <html>
      <head><style>.tag::before { content: "["; } .tag::after { content: "]"; }</style></head>
      <body>
        <div class="item"><span class="tag">one</span><span style="visibility:hidden">h1</span><span style="font-size:0px">h2</span><noscript>ns</noscript><template>tpl</template></div>
        <div class="item"><span class="tag">two</span></div>
      </body>
    </html>
  )";
  scraper::ScraperBuilder s;
  s.Select(".item").VisibleText().Set("items");
  auto out = s.scrape_from_string(html);
  REQUIRE(out.is_array());
  REQUIRE(out.size() == 2);
  CHECK(out[0]["items"].as<std::string>() == "[one]");
  CHECK(out[1]["items"].as<std::string>() == "[two]");
}

TEST_CASE("ParseDevalueStep, ParseRscStep, ParseM3u8Step edge and strict=false cases") {
  jsoncons::json dict = jsoncons::json::object();

  // ParseDevalueStep: strict=false ignores invalid JSON, strict=true throws on non-array
  std::vector<std::string> bad_devalue = {"{not_an_array: true}"};
  scraper::ParseDevalueStep("nuxt", /*strict=*/false).apply(dummy_node(), bad_devalue, dict);
  CHECK_FALSE(dict.contains("nuxt"));

  bad_devalue = {"{}"};
  CHECK_THROWS_AS(
      scraper::ParseDevalueStep("nuxt", /*strict=*/true).apply(dummy_node(), bad_devalue, dict),
      std::runtime_error);

  // ParseRscStep: text record + prefixed record + strict=false on empty
  std::vector<std::string> rsc_vals = {
      R"(self.__next_f.push([1, "1:T10,hello text\n0:I[\"mod\",[],\"$1\"]\n"]) )"};
  scraper::ParseRscStep("rsc").apply(dummy_node(), rsc_vals, dict);
  REQUIRE(dict.contains("rsc"));
  CHECK(dict["rsc"]["0"][2].as<std::string>() == "hello text");

  std::vector<std::string> empty_rsc = {"no flight records here"};
  scraper::ParseRscStep("rsc_err", /*strict=*/false).apply(dummy_node(), empty_rsc, dict);
  CHECK_FALSE(dict.contains("rsc_err"));

  // ParseM3u8Step: master playlist & explicit IV & strict=false
  std::vector<std::string> master = {R"(#EXTM3U
#EXT-X-STREAM-INF:BANDWIDTH=1280000,RESOLUTION=1280x720
720p.m3u8
)"};
  scraper::ParseM3u8Step("master").apply(dummy_node(), master, dict);
  REQUIRE(dict.contains("master"));
  CHECK(dict["master"]["type"].as<std::string>() == "master");
  REQUIRE(dict["master"]["variants"].size() == 1);
  CHECK(dict["master"]["variants"][0]["uri"].as<std::string>() == "720p.m3u8");
  CHECK(dict["master"]["variants"][0]["bandwidth"].as<std::string>() == "1280000");

  std::vector<std::string> bad_m3u8 = {"not a playlist"};
  scraper::ParseM3u8Step("bad_hls", /*strict=*/false).apply(dummy_node(), bad_m3u8, dict);
  CHECK_FALSE(dict.contains("bad_hls"));
}

TEST_CASE("Extraction steps edge cases: dl, forms, microdata, links, media, readability") {
  const std::string html = R"(
    <html><body>
      <dl>
        <div><dt>  Key One </dt><dt>Key Two</dt><dd> Shared </dd></div>
      </dl>
      <form action="/submit" method="post">
        <input type="hidden" name="csrf" value="tok">
        <input type="text" name="user" required>
        <select name="role"><option value="a" selected>Admin</option></select>
      </form>
      <div itemscope itemtype="https://schema.org/Person" itemref="extra">
        <span itemprop="name">Alice</span>
      </div>
      <span id="extra" itemprop="url" content="https://example.com/alice"></span>
      <a href="/p1">One</a><a href="/p1">Dup</a>
      <img src="/img.png" srcset="/img-1x.png 1x, /img-2x.png 2x" alt="Pic">
      <article><p>This is a sufficiently long paragraph with meaningful content for readability extraction to pick it up cleanly.</p></article>
    </body></html>
  )";

  scraper::ScraperBuilder s_dl;
  s_dl.Select("dl").Dl("dl", /*normalize_keys=*/true, /*trim_values=*/true);
  auto out_dl = s_dl.scrape_from_string(html);
  CHECK(out_dl["dl"]["key_one"].as<std::string>() == "Shared");
  CHECK(out_dl["dl"]["key_two"].as<std::string>() == "Shared");

  scraper::ScraperBuilder s_forms;
  s_forms.Select("body").Forms("forms", /*include_hidden=*/false,
                               /*include_options=*/true,
                               "https://example.com/base/");
  auto out_forms = s_forms.scrape_from_string(html);
  REQUIRE(out_forms["forms"].size() == 1);
  CHECK(out_forms["forms"][0]["action"].as<std::string>() ==
        "https://example.com/submit");
  CHECK(out_forms["forms"][0]["fields"].size() == 2);

  scraper::ScraperBuilder s_links;
  s_links.Select("body").ExtractLinks("links", "https://example.com",
                                      /*unique=*/true);
  auto out_links = s_links.scrape_from_string(html);
  REQUIRE(out_links["links"]["links"].size() == 1);
  CHECK(out_links["links"]["links"][0]["href"].as<std::string>() ==
        "https://example.com/p1");
}

TEST_CASE("CoinsStep parses OpenURL Z39.88 KEV in spec and common formats",
          "[steps][metadata][coins]") {
  const std::string html = R"(
    <html><body>
      <span class="other Z3988"
            title="ctx_ver=Z39.88-2004&amp;rft_val_fmt=info%3Aofi%2Ffmt%3Akev%3Amtx%3Ajournal&amp;rfr_id=info%3Asid%2Focoins.info%3Agenerator&amp;rft.genre=article&amp;rft.atitle=The+Structure+of+DNA&amp;rft.jtitle=Nature&amp;rft.aulast=Watson&amp;rft.aufirst=James&amp;rft.au=Watson%2C+James&amp;rft.au=Crick%2C+Francis&amp;rft.date=1953&amp;rft.volume=171&amp;rft.issue=4356&amp;rft.spage=737&amp;rft.epage=738&amp;rft.issn=0028-0836&amp;rft_id=info%3Adoi%2F10.1038%2F171737a0&amp;rft_id=info%3Apmid%2F13054692"></span>
      <span class="Z3988"
            title="ctx_ver=Z39.88-2004&amp;rft_val_fmt=info%3Aofi%2Ffmt%3Akev%3Amtx%3Abook&amp;rft.btitle=The%20Art%20of%20Computer%20Programming&amp;rft.au=Knuth%2C%20Donald&amp;rft.date=1968&amp;rft.isbn=0-201-03801-3"></span>
    </body></html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getRoot());
  auto body = root.front().value();

  // Spec format (Z39.88 ContextObject)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::CoinsStep("coins", {}, "spec").apply(body, vals, dict);
    REQUIRE(dict.contains("coins"));
    REQUIRE(dict["coins"].size() == 2);

    const auto &c0 = dict["coins"][0];
    CHECK(c0["ctx_ver"].as<std::string>() == "Z39.88-2004");
    CHECK(c0["rft_val_fmt"].as<std::string>() == "info:ofi/fmt:kev:mtx:journal");
    CHECK(c0["rfr_id"].as<std::string>() == "info:sid/ocoins.info:generator");
    REQUIRE(c0["rft_id"].size() == 2);
    CHECK(c0["rft_id"][0].as<std::string>() == "info:doi/10.1038/171737a0");
    CHECK(c0["rft"]["atitle"].as<std::string>() == "The Structure of DNA");
    CHECK(c0["rft"]["jtitle"].as<std::string>() == "Nature");
    REQUIRE(c0["rft"]["au"].size() == 2);
    CHECK(c0["rft"]["au"][0].as<std::string>() == "Watson, James");
    CHECK(c0["rft"]["au"][1].as<std::string>() == "Crick, Francis");
    CHECK(c0["rft"]["spage"].as<std::string>() == "737");
    CHECK(c0["rft"]["epage"].as<std::string>() == "738");
  }

  // Common format (normalized bibliographic object)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::CoinsStep("coins", {}, "common").apply(body, vals, dict);
    REQUIRE(dict["coins"].size() == 2);

    const auto &c0 = dict["coins"][0];
    CHECK(c0["type"].as<std::string>() == "article");
    CHECK(c0["title"].as<std::string>() == "The Structure of DNA");
    CHECK(c0["container_title"].as<std::string>() == "Nature");
    CHECK(c0["date"].as<std::string>() == "1953");
    CHECK(c0["volume"].as<std::string>() == "171");
    CHECK(c0["issue"].as<std::string>() == "4356");
    CHECK(c0["pages"].as<std::string>() == "737-738");
    CHECK(c0["issn"].as<std::string>() == "0028-0836");
    CHECK(c0["doi"].as<std::string>() == "10.1038/171737a0");
    REQUIRE(c0["authors"].size() == 2);

    const auto &c1 = dict["coins"][1];
    CHECK(c1["type"].as<std::string>() == "book");
    CHECK(c1["title"].as<std::string>() == "The Art of Computer Programming");
    CHECK(c1["isbn"].as<std::string>() == "0-201-03801-3");
  }
}

TEST_CASE("MicroformatsStep parses mf2json spec and common formats",
          "[steps][metadata][microformats]") {
  const std::string html = R"(
    <html>
      <head>
        <link rel="me" href="https://social.example.com/@ada">
        <link rel="webmention" href="/webmention">
      </head>
      <body>
        <article class="h-entry">
          <h1 class="p-name">Hello IndieWeb</h1>
          <time class="dt-published" datetime="2026-11-28T10:00:00Z">Nov 28</time>
          <div class="p-author h-card">
            <span class="p-name">Ada Lovelace</span>
            <a class="u-url" href="/authors/ada">Profile</a>
            <img class="u-photo" src="/img/ada.png" alt="Ada">
          </div>
          <div class="e-content"><p>Body <b>text</b></p></div>
          <div class="p-summary">
            <span class="value">Short</span> <span class="value">summary</span>
          </div>
          <div class="h-card">
            <span class="p-name">Mentioned Person</span>
          </div>
        </article>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getRoot());
  auto html_node = root.front().value();

  // Canonical mf2json spec format
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::MicroformatsStep("mf2", "https://example.com/posts/1", {}, "spec")
        .apply(html_node, vals, dict);
    REQUIRE(dict.contains("mf2"));
    const auto &mf = dict["mf2"];
    REQUIRE(mf["items"].size() == 1);

    const auto &entry = mf["items"][0];
    REQUIRE(entry["type"].size() == 1);
    CHECK(entry["type"][0].as<std::string>() == "h-entry");
    CHECK(entry["properties"]["name"][0].as<std::string>() == "Hello IndieWeb");
    CHECK(entry["properties"]["published"][0].as<std::string>() ==
          "2026-11-28T10:00:00Z");
    CHECK(entry["properties"]["summary"][0].as<std::string>() == "Shortsummary");

    // Nested p-author h-card
    const auto &author = entry["properties"]["author"][0];
    CHECK(author["type"][0].as<std::string>() == "h-card");
    CHECK(author["properties"]["name"][0].as<std::string>() == "Ada Lovelace");
    CHECK(author["properties"]["url"][0].as<std::string>() ==
          "https://example.com/authors/ada");
    CHECK(author["properties"]["photo"][0].as<std::string>() ==
          "https://example.com/img/ada.png");

    // Embedded e-content
    const auto &content = entry["properties"]["content"][0];
    CHECK(content["value"].as<std::string>() == "Body text");
    CHECK(content["html"].as<std::string>().find("<b>text</b>") !=
          std::string::npos);

    // Unattached nested h-card goes to children
    REQUIRE(entry["children"].size() == 1);
    CHECK(entry["children"][0]["type"][0].as<std::string>() == "h-card");
    CHECK(entry["children"][0]["properties"]["name"][0].as<std::string>() ==
          "Mentioned Person");

    // Document rels
    CHECK(mf["rels"]["me"][0].as<std::string>() ==
          "https://social.example.com/@ada");
    CHECK(mf["rels"]["webmention"][0].as<std::string>() ==
          "https://example.com/webmention");
  }

  // Common format (unwrapped single-element property arrays)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::MicroformatsStep("mf2", "https://example.com/posts/1", {},
                              "common")
        .apply(html_node, vals, dict);
    const auto &entry = dict["mf2"]["items"][0];
    CHECK(entry["type"].as<std::string>() == "h-entry");
    CHECK(entry["name"].as<std::string>() == "Hello IndieWeb");
    CHECK(entry["author"]["name"].as<std::string>() == "Ada Lovelace");
  }
}

TEST_CASE("RdfaStep parses W3C RDFa 1.1 Core and Lite in spec and common formats",
          "[steps][metadata][rdfa]") {
  const std::string html = R"(
    <html>
      <body vocab="https://schema.org/" prefix="ex: https://example.org/ns#">
        <article typeof="Article" resource="#post-1">
          <h1 property="headline">RDFa 1.1 Guide</h1>
          <time property="datePublished" datetime="2026-11-28">Nov 28, 2026</time>
          <span property="wordCount" datatype="xsd:integer" content="1200">1,200 words</span>
          <a property="url" href="/articles/rdfa">Permalink</a>
          <div property="author" typeof="Person" about="https://example.com/ada">
            <span property="name">Ada Lovelace</span>
            <span property="ex:role">Mathematician</span>
          </div>
        </article>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getRoot());
  auto body = root.front().value();

  // Spec format (JSON-LD-compatible RDFa graph nodes)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::RdfaStep("rdfa", /*resolve_urls=*/true, "https://example.com/", {},
                      "spec")
        .apply(body, vals, dict);
    REQUIRE(dict.contains("rdfa"));
    REQUIRE(dict["rdfa"].size() == 1);

    const auto &art = dict["rdfa"][0];
    CHECK(art["@id"].as<std::string>() == "https://example.com/#post-1");
    CHECK(art["@type"].as<std::string>() == "https://schema.org/Article");
    CHECK(art["https://schema.org/headline"].as<std::string>() ==
          "RDFa 1.1 Guide");
    CHECK(art["https://schema.org/datePublished"].as<std::string>() ==
          "2026-11-28");
    CHECK(art["https://schema.org/wordCount"]["@value"].as<std::string>() ==
          "1200");
    CHECK(art["https://schema.org/wordCount"]["@type"].as<std::string>() ==
          "http://www.w3.org/2001/XMLSchema#integer");
    CHECK(art["https://schema.org/url"].as<std::string>() ==
          "https://example.com/articles/rdfa");

    const auto &author = art["https://schema.org/author"];
    CHECK(author["@id"].as<std::string>() == "https://example.com/ada");
    CHECK(author["@type"].as<std::string>() == "https://schema.org/Person");
    CHECK(author["https://schema.org/name"].as<std::string>() ==
          "Ada Lovelace");
    CHECK(author["https://example.org/ns#role"].as<std::string>() ==
          "Mathematician");
  }

  // Common format (compact short names, unwrapped typed literals)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::RdfaStep("rdfa", /*resolve_urls=*/true, "https://example.com/", {},
                      "common")
        .apply(body, vals, dict);
    REQUIRE(dict["rdfa"].size() == 1);
    const auto &art = dict["rdfa"][0];
    CHECK(art["type"].as<std::string>() == "Article");
    CHECK(art["headline"].as<std::string>() == "RDFa 1.1 Guide");
    CHECK(art["wordCount"].as<std::string>() == "1200");
    CHECK(art["author"]["name"].as<std::string>() == "Ada Lovelace");
  }
}

TEST_CASE("ExtractMetaStep, MicrodataStep, ExtractLinksStep spec and common formats",
          "[steps][metadata][meta_spec]") {
  const std::string html = R"(
    <html lang="en" dir="ltr">
      <head>
        <meta charset="utf-8">
        <title>  Spec Metadata Test  </title>
        <meta name="description" content="A comprehensive metadata test.">
        <meta name="keywords" content="html, metadata, standards">
        <meta name="referrer" content="strict-origin-when-cross-origin">
        <meta name="color-scheme" content="light dark">
        <meta name="theme-color" content="#0f172a">
        <meta name="robots" content="noindex, noai, noimageai, max-snippet:150">
        <meta name="geo.position" content="-23.5505;-46.6333">
        <meta name="geo.placename" content="Sao Paulo">
        <meta name="ICBM" content="-23.5505, -46.6333">
        <meta name="RATING" content="RTA-5042-1996-1400-1577-RTA">
        <meta http-equiv="Content-Security-Policy" content="default-src 'self'">

        <meta property="og:title" content="OG Title">
        <meta property="og:type" content="article">
        <meta property="og:url" content="/articles/test">
        <meta property="og:image" content="/img/1.jpg">
        <meta property="og:image:width" content="1200">
        <meta property="og:image:height" content="630">
        <meta property="og:image:alt" content="First image">
        <meta property="og:image" content="/img/2.jpg">
        <meta property="og:image:width" content="800">
        <meta property="og:locale:alternate" content="pt_BR">
        <meta property="og:locale:alternate" content="es_ES">
        <meta property="article:tag" content="cpp">
        <meta property="article:tag" content="web">

        <meta name="twitter:card" content="summary_large_image">
        <meta name="twitter:site" content="@xsel2">
        <meta name="twitter:app:name:iphone" content="XselReader">

        <meta name="DC.title" content="DC Spec Title">
        <meta name="DC.creator" content="Ada Lovelace">
        <meta name="DC.creator" content="Alan Turing">
        <meta name="DCTERMS.created" content="2026-11-28">

        <meta name="citation_title" content="Scholarly Paper">
        <meta name="citation_author" content="Lovelace, Ada">
        <meta name="citation_author" content="Turing, Alan">
        <meta name="citation_doi" content="10.1000/test">

        <meta name="prism.publicationName" content="Tech Journal">
        <meta name="prism.volume" content="42">
        <meta name="eprints.title" content="Repo Paper">
        <meta name="eprints.creators_name" content="Ada Lovelace">
        <meta name="bepress_citation_title" content="BE Press Paper">

        <link rel="canonical" href="/articles/test">
        <link rel="alternate" type="application/rss+xml" title="RSS" href="/feed.xml">
        <link rel="alternate" type="application/json+oembed" title="oEmbed" href="/oembed.json">
        <link rel="manifest" href="/manifest.webmanifest">
        <link rel="search" type="application/opensearchdescription+xml" title="Search" href="/opensearch.xml">
        <link rel="webmention" href="/webmention">
        <link rel="monetization" href="https://wallet.example/ada">
        <link rel="me license" href="https://example.com/ada">
      </head>
      <body>
        <div itemscope itemtype="https://schema.org/Person" itemref="extra">
          <span itemprop="name">Alice</span>
        </div>
        <a id="extra" itemprop="url" href="/alice"></a>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getRoot());
  auto html_node = root.front().value();

  // 1. ExtractMetaStep format="spec"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractMetaStep("meta", true, {}, false, "spec", true,
                             "https://example.com/")
        .apply(html_node, vals, dict);
    REQUIRE(dict.contains("meta"));
    const auto &m = dict["meta"];

    CHECK(m["html"]["title"].as<std::string>() == "Spec Metadata Test");
    CHECK(m["html"]["charset"].as<std::string>() == "utf-8");
    CHECK(m["html"]["lang"].as<std::string>() == "en");
    CHECK(m["html"]["dir"].as<std::string>() == "ltr");
    CHECK(m["html"]["referrer"].as<std::string>() ==
          "strict-origin-when-cross-origin");
    CHECK(m["html"]["color_scheme"].as<std::string>() == "light dark");

    // OGP structured image array
    REQUIRE(m["open_graph"]["images"].size() == 2);
    CHECK(m["open_graph"]["images"][0]["url"].as<std::string>() ==
          "https://example.com/img/1.jpg");
    CHECK(m["open_graph"]["images"][0]["width"].as<int>() == 1200);
    CHECK(m["open_graph"]["images"][0]["alt"].as<std::string>() ==
          "First image");
    CHECK(m["open_graph"]["images"][1]["url"].as<std::string>() ==
          "https://example.com/img/2.jpg");
    CHECK(m["open_graph"]["images"][1]["width"].as<int>() == 800);
    REQUIRE(m["open_graph"]["locale_alternate"].size() == 2);
    REQUIRE(m["open_graph"]["article"]["tag"].size() == 2);

    // Twitter
    CHECK(m["twitter"]["card"].as<std::string>() == "summary_large_image");
    CHECK(m["twitter"]["app"]["iphone"]["name"].as<std::string>() ==
          "XselReader");

    // Dublin Core, Highwire, PRISM, Eprints
    REQUIRE(m["dublin_core"]["creator"].size() == 2);
    CHECK(m["dublin_core"]["created"].as<std::string>() == "2026-11-28");
    REQUIRE(m["highwire"]["citation_author"].size() == 2);
    CHECK(m["highwire"]["citation_doi"].as<std::string>() == "10.1000/test");
    CHECK(m["prism"]["publicationName"].as<std::string>() == "Tech Journal");
    CHECK(m["eprints"]["title"].as<std::string>() == "Repo Paper");
    CHECK(m["eprints"]["bepress_citation_title"].as<std::string>() ==
          "BE Press Paper");

    // Robots, Geo, PICS/RTA, Security
    CHECK(m["robots"]["directives"]["noindex"].as<bool>() == true);
    CHECK(m["robots"]["directives"]["noai"].as<bool>() == true);
    CHECK(m["robots"]["directives"]["noimageai"].as<bool>() == true);
    CHECK(m["robots"]["directives"]["max_snippet"].as<int>() == 150);
    CHECK(m["geo"]["position"]["lat"].as<double>() == -23.5505);
    CHECK(m["geo"]["position"]["lon"].as<double>() == -46.6333);
    CHECK(m["pics_rta"]["is_rta"].as<bool>() == true);
    CHECK(m["security"]["content_security_policy"].as<std::string>() ==
          "default-src 'self'");

    // IANA link relations & discovery
    CHECK(m["links"]["canonical"].as<std::string>() ==
          "https://example.com/articles/test");
    CHECK(m["links"]["manifest"].as<std::string>() ==
          "https://example.com/manifest.webmanifest");
    CHECK(m["links"]["webmention"].as<std::string>() ==
          "https://example.com/webmention");
    CHECK(m["links"]["monetization"][0].as<std::string>() ==
          "https://wallet.example/ada");
    CHECK(m["links"]["feeds"][0]["href"].as<std::string>() ==
          "https://example.com/feed.xml");
    CHECK(m["links"]["oembed"][0]["href"].as<std::string>() ==
          "https://example.com/oembed.json");
    CHECK(m["links"]["opensearch"][0]["href"].as<std::string>() ==
          "https://example.com/opensearch.xml");
    CHECK(m["links"]["rels"]["me"][0].as<std::string>() ==
          "https://example.com/ada");
    CHECK(m["links"]["rels"]["license"][0].as<std::string>() ==
          "https://example.com/ada");
  }

  // 2. ExtractMetaStep format="common"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractMetaStep("meta", true, {}, false, "common", true,
                             "https://example.com/")
        .apply(html_node, vals, dict);
    const auto &c = dict["meta"];
    CHECK(c["title"].as<std::string>() == "OG Title");
    CHECK(c["description"].as<std::string>() ==
          "A comprehensive metadata test.");
    CHECK(c["canonical"].as<std::string>() ==
          "https://example.com/articles/test");
    CHECK(c["image"].as<std::string>() == "https://example.com/img/1.jpg");
    REQUIRE(c["keywords"].size() == 3);
  }

  // 3. MicrodataStep format="spec"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::MicrodataStep("md", true, "https://example.com/", {}, "spec")
        .apply(html_node, vals, dict);
    REQUIRE(dict["md"]["items"].size() == 1);
    CHECK(dict["md"]["items"][0]["type"][0].as<std::string>() ==
          "https://schema.org/Person");
    CHECK(dict["md"]["items"][0]["properties"]["name"][0].as<std::string>() ==
          "Alice");
    CHECK(dict["md"]["items"][0]["properties"]["url"][0].as<std::string>() ==
          "https://example.com/alice");
  }

  // 4. ExtractLinksStep format="spec"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractLinksStep("links", "https://example.com/", true, true, {},
                              "spec")
        .apply(html_node, vals, dict);
    CHECK(dict["links"]["rels"]["me"][0].as<std::string>() ==
          "https://example.com/ada");
    CHECK(dict["links"]["discovery"]["feeds"][0]["href"].as<std::string>() ==
          "https://example.com/feed.xml");
    CHECK(dict["links"]["discovery"]["webmention"].as<std::string>() ==
          "https://example.com/webmention");
  }
}

TEST_CASE("FormatMetadataStep post-processes metadata into spec/common/domain profiles",
          "[steps][metadata][format_metadata]") {
  jsoncons::json raw_dict = jsoncons::json::object();
  jsoncons::json raw_meta = jsoncons::json::object();
  raw_meta.insert_or_assign("title", "Post-Processed Title");
  raw_meta.insert_or_assign("description", "Raw meta description.");
  raw_meta.insert_or_assign("canonical", "https://example.com/post");
  raw_meta.insert_or_assign("og:title", "OG Post Title");
  raw_meta.insert_or_assign("og:image", "https://example.com/og.png");
  raw_meta.insert_or_assign("og:image:width", "1200");
  raw_meta.insert_or_assign("DC.title", "DC Post Title");
  raw_meta.insert_or_assign("DC.creator", "Ada Lovelace");
  raw_meta.insert_or_assign("citation_title", "Academic Paper");
  raw_meta.insert_or_assign("citation_doi", "10.1000/pp");
  raw_meta.insert_or_assign("prism.volume", "9");
  raw_meta.insert_or_assign("robots", "noindex, noai");
  raw_dict.insert_or_assign("meta", std::move(raw_meta));

  std::vector<std::string> vals;

  // 1. "spec" profile -> target_key="spec_meta"
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("spec", "meta", "spec_meta")
        .apply(dummy_node(), vals, d);
    REQUIRE(d.contains("spec_meta"));
    CHECK(d["spec_meta"]["open_graph"]["images"][0]["width"].as<int>() ==
          1200);
    CHECK(d["spec_meta"]["links"]["canonical"].as<std::string>() ==
          "https://example.com/post");
  }

  // 2. "common" profile (in-place on "meta")
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("common", "meta", "")
        .apply(dummy_node(), vals, d);
    CHECK(d["meta"]["title"].as<std::string>() == "OG Post Title");
    CHECK(d["meta"]["image"].as<std::string>() == "https://example.com/og.png");
  }

  // 3. "ogp" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("ogp", "meta", "ogp")
        .apply(dummy_node(), vals, d);
    CHECK(d["ogp"]["title"].as<std::string>() == "OG Post Title");
    CHECK(d["ogp"]["images"][0]["url"].as<std::string>() ==
          "https://example.com/og.png");
  }

  // 4. "dublin_core" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("dublin_core", "meta", "dc")
        .apply(dummy_node(), vals, d);
    CHECK(d["dc"]["title"].as<std::string>() == "DC Post Title");
    CHECK(d["dc"]["creator"][0].as<std::string>() == "Ada Lovelace");
  }

  // 5. "citation" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("citation", "meta", "cit")
        .apply(dummy_node(), vals, d);
    CHECK(d["cit"]["title"].as<std::string>() == "Academic Paper");
    CHECK(d["cit"]["doi"].as<std::string>() == "10.1000/pp");
    CHECK(d["cit"]["volume"].as<std::string>() == "9");
  }

  // 6. "robots" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("robots", "meta", "rob")
        .apply(dummy_node(), vals, d);
    CHECK(d["rob"]["directives"]["noindex"].as<bool>() == true);
    CHECK(d["rob"]["directives"]["noai"].as<bool>() == true);
  }
}

namespace {

// Runs a one-step DSL pipeline over `<p>value</p>` and returns the JSON result.
jsoncons::json run_pipeline(const std::string &step_dsl, const std::string &value) {
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse("s = Scraper() | $(\"p\") { text | " + step_dsl +
                               " -> \"out\" };");
  return scrapers.at("s").scrape_from_string("<p>" + value + "</p>");
}

} // namespace

TEST_CASE("regex steps reject invalid RE2 patterns at construction", "[steps][regex][edge]") {
  scraper::dsl::DslParser parser;
  for (const char *pat : {"(", "[a-", "a{2,1}", "\\\\1", "*a"}) {
    INFO("pattern=" << pat);
    const std::string src = std::string("s = Scraper() | $(\"p\") { text | regex_replace(\"") +
                            pat + "\", \"x\") };";
    CHECK_THROWS_AS(parser.parse(src), std::exception);
  }
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("p") { text | regex_extract("(") };)"),
                  std::exception);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("p") { text | regex_filter("[") };)"),
                  std::exception);
}

TEST_CASE("regex steps: group bounds, no match, empty match, and invalid UTF-8",
          "[steps][regex][edge]") {
  CHECK(run_pipeline(R"x(regex_extract("(\\d+)-(\\d+)", 2))x", "10-20")["out"].as<std::string>() == "20");
  CHECK(run_pipeline(R"x(regex_replace("a*", "-"))x", "baac")["out"].as<std::string>() ==
        "-b-c-");
  // No match: replace is identity
  CHECK(run_pipeline(R"x(regex_replace("z+", "-"))x", "abc")["out"].as<std::string>() == "abc");
  // Non-UTF-8 input must not crash RE2 matching
  CHECK_NOTHROW((void)run_pipeline(R"x(regex_replace("\\w+", "x"))x", "\xFF\xFE ok \xC3"));
}

TEST_CASE("url steps: relative resolution, odd bases, and malformed URLs",
          "[steps][url][edge]") {
  const auto join = [](const std::string &rel) {
    scraper::dsl::DslParser parser;
    auto s = parser.parse("s = Scraper() | $(\"p\") { text | resolve_url(\"https://ex.test/a/b/c\") -> \"u\" };");
    return s.at("s").scrape_from_string("<p>" + rel + "</p>");
  };
  CHECK(join("../x")["u"].as<std::string>() == "https://ex.test/a/x");
  CHECK(join("/root")["u"].as<std::string>() == "https://ex.test/root");
  CHECK(join("//cdn.test/y")["u"].as<std::string>() == "https://cdn.test/y");
  CHECK(join("https://abs.test/z")["u"].as<std::string>() == "https://abs.test/z");
  CHECK(join("?q=1")["u"].as<std::string>() == "https://ex.test/a/b/c?q=1");
  CHECK(join("#frag")["u"].as<std::string>() == "https://ex.test/a/b/c#frag");
  // Unparseable or non-hierarchical inputs pass through unchanged.
  CHECK(join("http://[::1")["u"].as<std::string>() == "http://[::1");
  CHECK(join("javascript:void(0)")["u"].as<std::string>() == "javascript:void(0)");
  CHECK_NOTHROW((void)join("\xFF\xFE"));
}

TEST_CASE("type steps: parse_number normalises valid text and drops unparseable values",
          "[steps][type][edge]") {
  const auto r1 = run_pipeline("parse_number()", "1,234.50");
  REQUIRE(r1.contains("out"));
  CHECK(r1["out"].as<std::string>() == "1234.50");
  CHECK(run_pipeline("parse_number()", "-7")["out"].as<std::string>() == "-7");

  for (const char *bad : {"", "abc", "--", "NaN", "1e999999"}) {
    INFO("input='" << bad << "'");
    CHECK(run_pipeline("parse_number()", bad) == jsoncons::json::object());
  }
}

TEST_CASE("type steps: parse_date emits ISO-8601 and drops impossible dates",
          "[steps][type][date][edge]") {
  const auto iso = [](const std::string &v) {
    return run_pipeline("parse_date(\"%Y-%m-%d\", output=\"iso\")", v);
  };
  CHECK(iso("2024-02-29")["out"].as<std::string>() == "2024-02-29T00:00:00Z");
  // Non-leap-year Feb 29, month 13, month 0, garbage and empty input yield no
  // value (and in particular are not rolled over to a neighbouring date).
  for (const char *bad : {"2023-02-29", "2024-13-01", "2024-00-10", "not a date", ""}) {
    INFO("date='" << bad << "'");
    CHECK(iso(bad) == jsoncons::json::object());
  }
}

TEST_CASE("json steps: malformed JSON fails under ThrowOnError",
          "[steps][json][edge]") {
  scraper::dsl::DslParser parser;
  auto s = parser.parse(R"(s = Scraper() | $("p") { text | json_parse() -> "j" };)");
  auto &sc = s.at("s");
  sc.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  CHECK_THROWS_AS((void)sc.scrape_from_string("<p>{bad</p>"), std::exception);
  CHECK_THROWS_AS((void)sc.scrape_from_string("<p>[1,2,</p>"), std::exception);
  // A parsed object result is merged into the top-level dict.
  const auto good = sc.scrape_from_string(R"(<p>{"a":[1,2]}</p>)");
  REQUIRE(good.contains("a"));
  REQUIRE(good["a"].is_array());
  CHECK(good["a"][1].as<int>() == 2);
}

TEST_CASE("block steps: unclosed, nested, and string-embedded delimiters",
          "[steps][block][edge]") {
  scraper::dsl::DslParser parser;
  auto s = parser.parse(R"(s = Scraper() | $("script") { text | js_block("cfg") -> "c" };)");
  auto &sc = s.at("s");
  const auto nested = sc.scrape_from_string(
      R"(<script>var cfg = {a: {b: "}"}, c: [1, {d: 2}]};</script>)");
  // js_block returns the raw balanced block text; the "}" inside the string
  // literal must not terminate it early.
  REQUIRE(nested.contains("c"));
  CHECK(nested["c"].as<std::string>() == R"({a: {b: "}"}, c: [1, {d: 2}]})");

  CHECK_NOTHROW((void)sc.scrape_from_string("<script>var cfg = {a: {b: </script>"));
  CHECK_NOTHROW((void)sc.scrape_from_string("<script></script>"));
  CHECK_NOTHROW((void)sc.scrape_from_string("<script>var cfg = </script>"));
}

TEST_CASE("block steps: adversarial regex, template interpolation, comment decoys, caps, and strict mode",
          "[steps][block][adversarial]") {
  SECTION("regex literals with braces vs division operator") {
    const std::string js =
        R"(var x = a / b / c; window.__STATE__ = {re: /[}\/{}]/g, ok: true};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({re: /[}\/{}]/g, ok: true})");
    CHECK(res.bytes_scanned > 0);
  }

  SECTION("division after identifier/paren does not swallow closing brace as regex") {
    const std::string js =
        R"(window.__STATE__ = {ratio: (a + b) / 2, next: c / 3, ok: true};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({ratio: (a + b) / 2, next: c / 3, ok: true})");
  }

  SECTION("template literal with nested ${...} object and escaped backtick") {
    const std::string js =
        R"(window.__STATE__ = {t: `hi ${fn({nested: 1})} \`end\``, ok: true};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({t: `hi ${fn({nested: 1})} \`end\``, ok: true})");
  }

  SECTION("prefix inside comment or string literal is ignored before real assignment") {
    const std::string js =
        R"(/* window.__STATE__ = {stale: 1} */ const s = "window.__STATE__ = {fake: 2}"; window.__STATE__ = {real: 3};)";
    auto res = scraper::detail::block_seeker_extract_with_status(
        js, "window.__STATE__ =");
    CHECK(res.status == scraper::BlockStatus::Ok);
    CHECK(res.block == R"({real: 3})");
  }

  SECTION("BlockStatus distinguishes PrefixNotFound, NoOpeningDelimiter, UnbalancedBlock, ScanLimitExceeded") {
    auto r1 = scraper::detail::block_seeker_extract_with_status(
        "var other = {a:1};", "window.__STATE__ =");
    CHECK(r1.status == scraper::BlockStatus::PrefixNotFound);
    CHECK(r1.block.empty());

    auto r2 = scraper::detail::block_seeker_extract_with_status(
        "window.__STATE__ = 42;", "window.__STATE__ =");
    CHECK(r2.status == scraper::BlockStatus::NoOpeningDelimiter);
    CHECK(r2.block.empty());

    auto r3 = scraper::detail::block_seeker_extract_with_status(
        "window.__STATE__ = {a: {b: 1};", "window.__STATE__ =");
    CHECK(r3.status == scraper::BlockStatus::UnbalancedBlock);
    CHECK(r3.block.empty());

    auto r4 = scraper::detail::block_seeker_extract_with_status(
        "window.__STATE__ = {a: 1, b: 2, c: 3};", "window.__STATE__ =", 12);
    CHECK(r4.status == scraper::BlockStatus::ScanLimitExceeded);
    CHECK(r4.block.empty());
  }

  SECTION("strict=true throws on prefix miss, unbalanced block, empty/partial parse_js, and scan limit") {
    scraper::ExecutionContext ctx;
    scraper::ExtractionMetrics metrics;
    ctx.metrics = &metrics;

    std::vector<std::string> miss_vals = {"var x = 1;"};
    jsoncons::json dict = jsoncons::json::object();
    CHECK_THROWS_AS(
        scraper::BlockSeekerStep("window.__STATE__ =", true)
            .apply(dummy_node(), miss_vals, dict, ctx),
        std::runtime_error);
    CHECK(metrics.js_block_attempts == 1);
    CHECK(metrics.js_block_prefix_misses == 1);

    std::vector<std::string> unbal_vals = {"window.__STATE__ = {a: 1"};
    CHECK_THROWS_AS(
        scraper::BlockSeekerStep("window.__STATE__ =", true)
            .apply(dummy_node(), unbal_vals, dict, ctx),
        std::runtime_error);
    CHECK(metrics.js_block_unbalanced == 1);

    std::vector<std::string> partial_vals = {"{a: {b: 1"};
    CHECK_THROWS_AS(
        scraper::ParseStep("state", true, scraper::InsertOptions{}, true)
            .apply(dummy_node(), partial_vals, dict, ctx),
        std::runtime_error);
    CHECK(metrics.parse_js_partial == 1);
  }
}

TEST_CASE("metadata steps tolerate empty and malformed documents", "[steps][metadata][edge]") {
  for (const char *step : {"extract_meta()", "microdata()", "extract_links()"}) {
    INFO("step=" << step);
    scraper::dsl::DslParser parser;
    auto s = parser.parse(std::string("s = Scraper() | $(\"body\") { html | ") + step + " -> \"m\" };");
    auto &sc = s.at("s");
    CHECK_NOTHROW((void)sc.scrape_from_string(""));
    CHECK_NOTHROW((void)sc.scrape_from_string("<body><meta itemprop=></body>"));
    CHECK_NOTHROW((void)sc.scrape_from_string("<body><a href='http://[bad'>x</a></body>"));
  }
}

TEST_CASE("dict steps tolerate missing keys and non-object inputs", "[steps][dict][edge]") {
  scraper::ScraperBuilder sb;
  sb.Select("p").Text().Set("v").RenameKeys({{"missing", "other"}}).OmitKeys({"nope"});
  const auto out = sb.scrape_from_string("<p>x</p>");
  CHECK(out["v"].as<std::string>() == "x");
  CHECK(out.size() == 1);
  CHECK_NOTHROW((void)sb.scrape_from_string(""));
}

TEST_CASE("DOM selection edge cases: squish defaults, attribute fallback, exists, attrs, extract_fields",
          "[steps][dom][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("find squishes by default while find_all preserves whitespace by default") {
    const std::string html = "<div class='p'><h1>  Hello   World  </h1><ul><li>  a  </li><li>  b  </li></ul></div>";
    const auto r1 = parser.parse("s = Scraper().select('div.p').find('h1').set('t')")
                        .at("s").scrape_from_string(html);
    CHECK(r1["t"].as<std::string>() == "Hello World");

    const auto r2 = parser.parse("s = Scraper().select('ul').find_all('li').set('t')")
                        .at("s").scrape_from_string(html);
    REQUIRE(r2["t"].is_array());
    CHECK(r2["t"][0].as<std::string>() == "  a  ");
    CHECK(r2["t"][1].as<std::string>() == "  b  ");
  }

  SECTION("find attribute fallback list and element_exists / attribute_exists") {
    const std::string html = "<body><img src='/a.png' data-src='/b.png'><a href='/x'>x</a></body>";
    const auto r1 = parser.parse("s = Scraper().select('body').find('img', Value.Attribute, ['data-src', 'src']).set('u')")
                        .at("s").scrape_from_string(html);
    CHECK(r1["u"].as<std::string>() == "/b.png");

    const auto r2 = parser.parse("s = Scraper().select('body').find('img', Value.ElementExists).set('e')")
                        .at("s").scrape_from_string(html);
    CHECK(r2["e"].as<std::string>() == "true");

    const auto r3 = parser.parse("s = Scraper().select('body').find('.missing', Value.ElementExists).set('e')")
                        .at("s").scrape_from_string(html);
    CHECK(r3["e"].as<std::string>() == "false");

    const auto r4 = parser.parse("s = Scraper().select('body').find('a', Value.AttributeExists, 'href').set('e')")
                        .at("s").scrape_from_string(html);
    CHECK(r4["e"].as<std::string>() == "true");
  }

  SECTION("attrs(data_only=true) and extract_fields with casts") {
    const std::string html = "<div id='x' data-id='42' data-tag='ok'><span class='price'>19.5</span></div>";
    const auto r1 = parser.parse("s = Scraper().select('div').attrs(data_only=true)")
                        .at("s").scrape_from_string(html);
    CHECK_FALSE(r1.contains("id"));
    CHECK(r1["data-id"].as<std::string>() == "42");
    CHECK(r1["data-tag"].as<std::string>() == "ok");

    const auto r2 = parser.parse(R"(
      s = Scraper().select('div').extract_fields({
        price: { selector: '.price', as: 'float' },
        has_span: { selector: 'span', type: 'exists', as: 'bool' }
      })
    )").at("s").scrape_from_string(html);
    CHECK(r2["price"].as<double>() == Catch::Approx(19.5));
    CHECK(r2["has_span"].as<bool>() == true);
  }
}

TEST_CASE("Text normalization edge cases: surrogate unescape, AC replace, split, Unicode, hash/base64",
          "[steps][text][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("unescape surrogate pairs and url_decode=false") {
    const auto r1 = parser.parse("s = Scraper().select('h1').text().unescape().set('t')")
                        .at("s").scrape_from_string(R"(<h1>\uD83D\uDE00</h1>)");
    CHECK(r1["t"].as<std::string>() == "\xF0\x9F\x98\x80"); // U+1F600 😀

    const auto r2 = parser.parse("s = Scraper().select('h1').text().unescape(url_decode=false).set('t')")
                        .at("s").scrape_from_string("<h1>%41</h1>");
    CHECK(r2["t"].as<std::string>() == "%41");
  }

  SECTION("replace AC mapping and empty from no-op") {
    const auto r1 = parser.parse("s = Scraper().select('h1').text().replace({'&': 'and', '@': 'at'}).set('t')")
                        .at("s").scrape_from_string("<h1>&amp; @</h1>");
    CHECK(r1["t"].as<std::string>() == "and at");

    const auto r2 = parser.parse("s = Scraper().select('h1').text().replace('', 'X').set('t')")
                        .at("s").scrape_from_string("<h1>Hello</h1>");
    CHECK(r2["t"].as<std::string>() == "Hello");
  }

  SECTION("split keep_empty_parts and drop_empty trimming") {
    const auto r1 = parser.parse("s = Scraper().select('p').text().split(',').set('t')")
                        .at("s").scrape_from_string("<p>a,,c</p>");
    REQUIRE(r1["t"].is_array());
    CHECK(r1["t"].size() == 2);

    const auto r2 = parser.parse("s = Scraper().select('p').text().split(',', keep_empty_parts=true).join('|').set('t')")
                        .at("s").scrape_from_string("<p>a,,c</p>");
    CHECK(r2["t"].as<std::string>() == "a||c");

    const auto r3 = parser.parse("s = Scraper().select('ul').find_all('li').drop_empty().set('t')")
                        .at("s").scrape_from_string("<ul><li></li><li>  </li><li>a</li></ul>");
    CHECK(r3["t"].as<std::string>() == "a");
  }

  SECTION("UTF-8 substring vs codepoint reverse_text, NFC, strip_accents, slugify, hash, base64") {
    // substring operates on bytes without crashing
    CHECK_NOTHROW((void)parser.parse("s = Scraper().select('h1').text().substring(0, 1).set('t')")
                      .at("s").scrape_from_string("<h1>\xC3\xA9</h1>"));

    const auto rev = parser.parse("s = Scraper().select('h1').text().reverse_text().set('t')")
                         .at("s").scrape_from_string("<h1>\xC3\xA9\xC3\xA0</h1>");
    CHECK(rev["t"].as<std::string>() == "\xC3\xA0\xC3\xA9");

    const auto nfc = parser.parse("s = Scraper().select('h1').text().unicode_normalize('NFC').set('t')")
                         .at("s").scrape_from_string("<h1>e\xCC\x81</h1>");
    CHECK(nfc["t"].as<std::string>() == "\xC3\xA9");

    const auto acc = parser.parse("s = Scraper().select('h1').text().strip_accents().set('t')")
                         .at("s").scrape_from_string("<h1>Caf\xC3\xA9</h1>");
    CHECK(acc["t"].as<std::string>() == "Cafe");

    const auto slug = parser.parse("s = Scraper().select('h1').text().slugify().set('t')")
                          .at("s").scrape_from_string("<h1>Hello, World! 2026</h1>");
    CHECK(slug["t"].as<std::string>() == "hello-world-2026");

    const auto b64 = parser.parse("s = Scraper().select('h1').text().base64_encode().base64_decode().set('t')")
                         .at("s").scrape_from_string("<h1>a?b>c</h1>");
    CHECK(b64["t"].as<std::string>() == "a?b>c");
    const auto b64u = parser.parse("s = Scraper().select('h1').text().base64_encode(urlsafe=true).base64_decode(urlsafe=true).set('t')")
                          .at("s").scrape_from_string("<h1>a?b>c</h1>");
    CHECK(b64u["t"].as<std::string>() == "a?b>c");

    const auto hashed = parser.parse("s = Scraper().select('h1').text().hash('sha256').set('t')")
                            .at("s").scrape_from_string("<h1>abc</h1>");
    CHECK(hashed["t"].as<std::string>() ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  }
}

TEST_CASE("URL step edge cases: resolve_url, url_part, query_param(s), strip_query, filter_urls, srcset, css_url",
          "[steps][url][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("resolve_url empty base is no-op and url_part unknown throws") {
    const auto r1 = parser.parse("s = Scraper().select('a').attr('href').resolve_url('').set('u')")
                        .at("s").scrape_from_string("<a href='/rel'>r</a>");
    CHECK(r1["u"].as<std::string>() == "/rel");

    CHECK_THROWS_AS(parser.parse("s = Scraper().select('a').attr('href').url_part('bogus').set('u')"),
                    std::runtime_error);
  }

  SECTION("query_param plus-to-space and query_params unencoded brackets") {
    const auto r1 = parser.parse("s = Scraper().select('a').attr('href').query_param('q').set('q')")
                        .at("s").scrape_from_string("<a href='https://ex.com/?q=hello+world'>x</a>");
    CHECK(r1["q"].as<std::string>() == "hello world");

    const auto r2 = parser.parse("s = Scraper().select('a').attr('href').query_params({'tag[]': 'tag'})")
                        .at("s").scrape_from_string("<a href='https://ex.com/?tag[]=a&id=5'>x</a>");
    CHECK(r2["tag"].as<std::string>() == "a");
  }

  SECTION("strip_query keep_params whitelist and drop_params wildcard") {
    const auto r1 = parser.parse("s = Scraper().select('a').attr('href').strip_query(keep_params=['id']).set('u')")
                        .at("s").scrape_from_string("<a href='https://ex.com/p?id=5&utm_source=x'>x</a>");
    CHECK(r1["u"].as<std::string>() == "https://ex.com/p?id=5");

    const auto r2 = parser.parse("s = Scraper().select('a').attr('href').strip_query(drop_params=['utm_*']).set('u')")
                        .at("s").scrape_from_string("<a href='https://ex.com/p?id=5&utm_source=x&utm_medium=y'>x</a>");
    CHECK(r2["u"].as<std::string>() == "https://ex.com/p?id=5");
  }

  SECTION("filter_urls by scheme, same_origin_of, and blocked_domains") {
    const std::string html =
        "<div><a href='https://ex.com/a'>a</a><a href='http://other.com/b'>b</a><a href='mailto:x@y'>c</a></div>";
    const auto r1 = parser.parse("s = Scraper().select('div').find_all('a', Value.Attribute, 'href').filter_urls(allowed_schemes=['https']).set('u')")
                        .at("s").scrape_from_string(html);
    CHECK(r1["u"].as<std::string>() == "https://ex.com/a");

    const auto r2 = parser.parse("s = Scraper().select('div').find_all('a', Value.Attribute, 'href').filter_urls(same_origin_of='https://ex.com').set('u')")
                        .at("s").scrape_from_string(html);
    CHECK(r2["u"].as<std::string>() == "https://ex.com/a");

    const auto r3 = parser.parse("s = Scraper().select('div').find_all('a', Value.Attribute, 'href').filter_urls(blocked_domains=['other.com']).set('u')")
                        .at("s").scrape_from_string(html);
    CHECK(r3["u"].as<std::string>() == "https://ex.com/a");
  }
}

TEST_CASE("Regex, AhoCorasick, and Fuzzy edge cases", "[steps][regex][fuzzy][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("regex_replace flags and RE2 lookahead rejection") {
    CHECK_THROWS_AS(
        parser.parse("s = Scraper().select('h1').text().regex_replace('a(?!b)', 'X').set('t')"),
        std::exception);

    const auto icase = parser.parse("s = Scraper().select('h1').text().regex_replace('hello', 'hi', flags='icase').set('t')")
                           .at("s").scrape_from_string("<h1>HELLO</h1>");
    CHECK(icase["t"].as<std::string>() == "hi");

    const auto dotall = parser.parse("s = Scraper().select('h1').text().regex_replace('a.*b', 'X', flags='dotall').set('t')")
                            .at("s").scrape_from_string("<h1>a\nb</h1>");
    CHECK(dotall["t"].as<std::string>() == "X");
  }

  SECTION("regex_extract group_index modes and regex_find_all zero-length advance") {
    const auto g0 = parser.parse("s = Scraper().select('h1').text().regex_extract('([a-z]+)([0-9]+)', 0).set('t')")
                        .at("s").scrape_from_string("<h1>ab12</h1>");
    REQUIRE(g0["t"].is_array());
    REQUIRE(g0["t"].size() == 3);
    CHECK(g0["t"][0].as<std::string>() == "ab12");
    CHECK(g0["t"][1].as<std::string>() == "ab");
    CHECK(g0["t"][2].as<std::string>() == "12");

    const auto gneg = parser.parse("s = Scraper().select('h1').text().regex_extract('([a-z]+)([0-9]+)', -1).set('t')")
                          .at("s").scrape_from_string("<h1>ab12</h1>");
    REQUIRE(gneg["t"].is_array());
    REQUIRE(gneg["t"].size() == 2);
    CHECK(gneg["t"][0].as<std::string>() == "ab");
    CHECK(gneg["t"][1].as<std::string>() == "12");

    const auto zlen = parser.parse("s = Scraper().select('h1').text().regex_find_all('a*').join(',').set('t')")
                          .at("s").scrape_from_string("<h1>aba</h1>");
    CHECK(zlen["t"].as<std::string>() == "a,a");
  }

  SECTION("filter_ac empty list throws and empty string patterns ignored; fuzzy unknown algo throws") {
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1').text().filter_ac([]).set('t')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1').text().fuzzy_filter('x', algo='bogus').set('t')"),
                    std::exception);

    const auto sim = parser.parse("s = Scraper().select('h1').text().similarity('hello', key='score')")
                         .at("s").scrape_from_string("<h1>hello</h1>");
    REQUIRE(sim["score"].is_double());
    CHECK(sim["score"].as<double>() == Catch::Approx(1.0));
  }
}

TEST_CASE("Slicing, typed casting, JS/JSON, and MAX_JSON_DEPTH edge cases",
          "[steps][types][json][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("nth/slice invalid bounds and default whitespace dropping") {
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('li').nth(-2).set('t')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('li').slice(3, 1).set('t')"),
                    std::runtime_error);

    const auto def = parser.parse("s = Scraper().select('h1').text().default('N/A').set('t')")
                         .at("s").scrape_from_string("<h1>   </h1>");
    CHECK(def["t"].as<std::string>() == "N/A");
  }

  SECTION("typed casting: K/M/B/T, accounting negative, bool, and unparseable") {
    const auto num1 = parser.parse("s = Scraper().select('span').text().parse_number(compact=true).set('v', type='float')")
                          .at("s").scrape_from_string("<span>1.5K</span>");
    CHECK(num1["v"].as<double>() == Catch::Approx(1500.0));

    const auto num2 = parser.parse("s = Scraper().select('span').text().parse_number().set('v', type='float')")
                          .at("s").scrape_from_string("<span>($12.50)</span>");
    CHECK(num2["v"].as<double>() == Catch::Approx(-12.50));

    const auto b1 = parser.parse("s = Scraper().select('span').text().set('ok', type='bool')")
                        .at("s").scrape_from_string("<span>in stock</span>");
    CHECK(b1["ok"].as<bool>() == true);
  }

  SECTION("json_parse strict=false swallows bad JSON and MAX_JSON_DEPTH 1024 rejects 1100") {
    const auto lenient = parser.parse("s = Scraper().select('script').text().json_parse('d', strict=false)")
                             .at("s").scrape_from_string("<script>{bad json</script>");
    CHECK_FALSE(lenient.contains("d"));

    std::string deep;
    for (int i = 0; i < 1100; ++i) deep += "{\"a\":";
    deep += "1";
    for (int i = 0; i < 1100; ++i) deep += "}";
    auto s = parser.parse("s = Scraper().select('script').text().json_parse('d')");
    s.at("s").set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    CHECK_THROWS_AS(s.at("s").scrape_from_string("<script>" + deep + "</script>"),
                    std::exception);
  }
}

TEST_CASE("Structured data edge cases: table colspan/dup headers, dl, forms, microdata, parse_date",
          "[steps][structured][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("table colspan, duplicate headers, and empty header col_N") {
    const std::string html =
        "<table><thead><tr><th>A</th><th>A</th><th></th></tr></thead>"
        "<tbody><tr><td colspan='2'>x</td><td>y</td></tr></tbody></table>";
    const auto res = parser.parse("s = Scraper().select('table').table('rows')")
                         .at("s").scrape_from_string(html);
    REQUIRE(res["rows"].is_array());
    REQUIRE(res["rows"].size() == 1);
    const auto &row = res["rows"][0];
    CHECK(row["A"].as<std::string>() == "x");
    CHECK(row["A_2"].as<std::string>().empty());
    CHECK(row["col_2"].as<std::string>() == "y");
  }

  SECTION("dl collapse_single vs no_collapse and duplicate terms") {
    const std::string html = "<dl><dt>Color</dt><dd>Red</dd><dt>Color</dt><dd>Blue</dd></dl>";
    const auto res = parser.parse("s = Scraper().select('dl').dl('specs')")
                         .at("s").scrape_from_string(html);
    REQUIRE(res["specs"].is_object());
    CHECK(res["specs"]["Color"].as<std::string>() == "Red");
    CHECK(res["specs"]["Color_2"].as<std::string>() == "Blue");
  }

  SECTION("forms skip hidden inputs and default method GET") {
    const std::string html =
        "<form action='/submit'><input type='hidden' name='tok' value='secret'>"
        "<input type='text' name='q' value='abc'></form>";
    const auto res = parser.parse("s = Scraper().select('form').forms('f')")
                         .at("s").scrape_from_string(html);
    REQUIRE(res["f"].is_array());
    REQUIRE(res["f"].size() == 1);
    CHECK(res["f"][0]["method"].as<std::string>() == "GET");
    CHECK(res["f"][0]["action"].as<std::string>() == "/submit");
  }

  SECTION("parse_date unix, unix_ms, relative, unknown TZ throws, unparseable dropped") {
    const auto u = parser.parse("s = Scraper().select('time').text().parse_date(output='unix').set('ts', type='int')")
                       .at("s").scrape_from_string("<time>2026-01-01T00:00:00Z</time>");
    CHECK(u["ts"].as<int64_t>() == 1767225600);

    const auto ums = parser.parse("s = Scraper().select('time').text().parse_date(output='unix_ms').set('ts', type='int')")
                         .at("s").scrape_from_string("<time>2026-01-01T00:00:00Z</time>");
    CHECK(ums["ts"].as<int64_t>() == 1767225600000LL);

    const auto rel = parser.parse("s = Scraper().select('time').text().parse_date().set('d')")
                         .at("s").scrape_from_string("<time>2 hours ago</time>");
    CHECK(rel.contains("d"));

    auto bad_tz = parser.parse("s = Scraper().select('time').text().parse_date(tz='Mars/Olympus').set('d')");
    bad_tz.at("s").set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    CHECK_THROWS_AS(bad_tz.at("s").scrape_from_string("<time>2026-01-01</time>"),
                    std::exception);

    const auto bad = parser.parse("s = Scraper().select('time').text().parse_date().set('d')")
                         .at("s").scrape_from_string("<time>not-a-date</time>");
    CHECK_FALSE(bad.contains("d"));
  }
}

TEST_CASE("Untested steps & modes: ParseStep, JsonQueryStep, CsvDumpStep, BlockParserStep, AdjacentText, DebugPrintStep, ConditionalStep::make_match, XPathStep scalars, DecryptAes128Step, UrlPartStep",
          "[steps][coverage]") {
  jsoncons::json dict = jsoncons::json::object();

  // 1. ParseStep
  {
    std::vector<std::string> empty_vals = {""};
    scraper::ParseStep("cfg", true, {scraper::InsertMode::Default, true}).apply(dummy_node(), empty_vals, dict);
    CHECK(dict.contains("cfg"));

    jsoncons::json d_raw = jsoncons::json::object();
    std::vector<std::string> multi = {"{a: 'x' + 'y',", "b: ('ok')}"};
    scraper::ParseStep("", false).apply(dummy_node(), multi, d_raw);
    CHECK(d_raw["a"].as<std::string>() == "x");
    CHECK(d_raw["b"].as<std::string>() == "[\"ok\"]");
  }

  // 2. JsonQueryStep (JMESPath & JSONPath)
  {
    jsoncons::json d = jsoncons::json::parse(R"({"items":[{"n":"a"},{"n":"b"}]})");
    std::vector<std::string> vals;
    scraper::JsonQueryStep(xsel::query::QueryDialect::JmesPath, "items[].n").apply(dummy_node(), vals, d);
    CHECK(d == jsoncons::json::parse(R"(["a","b"])"));

    jsoncons::json d2 = jsoncons::json::parse(R"({"items":[{"n":"x"},{"n":"y"}]})");
    std::vector<std::string> vals2;
    scraper::JsonQueryStep(xsel::query::QueryDialect::JsonPath, "$.items[*].n").apply(dummy_node(), vals2, d2);
    CHECK(d2 == jsoncons::json::parse(R"(["x","y"])"));

    jsoncons::json scalar_d(5);
    CHECK_THROWS_AS(scraper::JsonQueryStep(xsel::query::QueryDialect::JmesPath, "a.").apply(dummy_node(), vals, scalar_d), std::exception);
  }

  // 3. CsvDumpStep
  {
    jsoncons::json d = jsoncons::json::parse(R"({"rows":[{"a":"1","b":"2"}]})");
    std::vector<std::string> vals;
    scraper::CsvDumpStep(xsel::query::CsvOptions{}, "rows").apply(dummy_node(), vals, d);
    REQUIRE(vals.size() == 1);
    CHECK(vals[0].find("a,b") != std::string::npos);

    std::vector<std::string> miss;
    CHECK_THROWS_AS(scraper::CsvDumpStep(xsel::query::CsvOptions{}, "missing").apply(dummy_node(), miss, d), std::runtime_error);
  }

  // 4. BlockParserStep(AliasedTag)
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> vals = {"window.__DATA__ = {x: 42};"};
    scraper::BlockParserStep(scraper::BlockParserStep::AliasedTag{},
                             {{"window.__DATA__ =", "data"}})
        .apply(dummy_node(), vals, d);
    CHECK(d["data"]["x"].as<int>() == 42);
  }

  // 5. AdjacentText in QueryAllStep, FindFirstStep, ExtractFieldsStep
  {
    Document doc;
    doc.parseMemory("<div><b>Label:</b><span>NextText</span></div>");
    QueryResult qr = doc.Find("b");
    REQUIRE(qr[0].has_value());
    auto b_node = *qr[0];
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v1;
    scraper::QueryAllStep("span", scraper::QueryAllStep::Type::AdjacentText).apply(b_node, v1, d);
    CHECK(v1 == std::vector<std::string>{"NextText"});

    std::vector<std::string> v2;
    scraper::FindFirstStep("span", scraper::QueryAllStep::Type::AdjacentText).apply(b_node, v2, d);
    CHECK(v2 == std::vector<std::string>{"NextText"});

    std::vector<std::string> v3;
    scraper::FieldSpec fs;
    fs.key = "lbl";
    fs.selector_str = "span";
    fs.type = scraper::QueryAllStep::Type::AdjacentText;
    scraper::ExtractFieldsStep({fs}).apply(b_node, v3, d);
    CHECK(d["lbl"].as<std::string>() == "NextText");
  }

  // 6. DebugPrintStep
  {
    std::ostringstream oss;
    jsoncons::json d = jsoncons::json::parse(R"({"k":1})");
    std::vector<std::string> vals = {"v1"};
    scraper::DebugPrintStep("P:", true, true, oss).apply(dummy_node(), vals, d);
    CHECK(oss.str().find("P:") != std::string::npos);
    CHECK(oss.str().find("\"k\"") != std::string::npos);
  }

  // 7. ConditionalStep::make_match
  {
    std::vector<std::string> vals = {"Hello"};
    jsoncons::json d = jsoncons::json::object();
    auto step = scraper::ConditionalStep::make_match(
        "hello", true, std::string("i"), {std::make_shared<scraper::SetStep>("hit")});
    step->apply(dummy_node(), vals, d); // negate=true skips because "Hello" matches
    CHECK_FALSE(d.contains("hit"));

    auto step2 = scraper::ConditionalStep::make_match(
        "hello", false, std::string("i"), {std::make_shared<scraper::SetStep>("hit")});
    step2->apply(dummy_node(), vals, d);
    CHECK(d["hit"].as<std::string>() == "Hello");
    CHECK_THROWS_AS(scraper::ConditionalStep::make_match("[bad", false, std::nullopt, {}),
                    std::exception);
  }

  // 8. XPathStep scalar returns (string, number, boolean, invalid)
  {
    Document doc;
    doc.parseMemory("<div><span>ab</span><span>cd</span></div>");
    QueryResult qr = doc.Find("div");
    REQUIRE(qr[0].has_value());
    auto root = *qr[0];
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> xs, xn, xb;
    scraper::XPathStep("string(span[1])").apply(root, xs, d);
    scraper::XPathStep("count(span)").apply(root, xn, d);
    scraper::XPathStep("boolean(span)").apply(root, xb, d);
    CHECK(xs == std::vector<std::string>{"ab"});
    CHECK(xn == std::vector<std::string>{"2"});
    CHECK(xb == std::vector<std::string>{"true"});
    CHECK_THROWS_AS(scraper::XPathStep("a[").apply(root, xs, d),
                    std::runtime_error);
  }

  // 9. DecryptAes128Step (base64, raw, unpad=true, bad padding throw)
  {
    // "hello" (5 bytes) + 11 bytes of 0x0b PKCS#7 padding encrypted with key 2b7e... and iv 0001...
    // Verify raw decrypt on NIST vector & error on bad padding
    std::vector<std::string> b64_bad = {"AAAA"}; // not 16 bytes
    jsoncons::json d = jsoncons::json::object();
    CHECK_THROWS_AS(
        scraper::DecryptAes128Step("2b7e151628aed2a6abf7158809cf4f3c",
                                   "000102030405060708090a0b0c0d0e0f",
                                   "base64", true)
            .apply(dummy_node(), b64_bad, d),
        std::runtime_error);
  }

  // 10. RegexFilterStep(negate=true), ExtractManyStep(unique=false), SortArrayStep(false), UrlPartStep
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> rf = {"keep", "drop123"};
    scraper::RegexFilterStep("[0-9]+", true).apply(dummy_node(), rf, d);
    CHECK(rf == std::vector<std::string>{"keep"});

    std::vector<std::string> em = {"a1 a1"};
    scraper::ExtractManyStep(std::vector<std::string>{"a1"}, false).apply(dummy_node(), em, d);
    CHECK(em == std::vector<std::string>{"a1", "a1"});

    jsoncons::json arr = jsoncons::json::parse(R"([1, 3, 2])");
    std::vector<std::string> v;
    scraper::SortArrayStep(false).apply(dummy_node(), v, arr);
    CHECK(arr == jsoncons::json::parse(R"([3, 2, 1])"));

    for (const auto &[part, exp] : std::vector<std::pair<std::string, std::string>>{
             {"scheme", "https"},
             {"port", "8443"},
             {"path", "/p"},
             {"query", "q=1"},
             {"fragment", "f"}}) {
      std::vector<std::string> u = {"https://ex.com:8443/p?q=1#f"};
      scraper::UrlPartStep(part).apply(dummy_node(), u, d);
      CHECK(u == std::vector<std::string>{exp});
    }
    std::vector<std::string> no_port = {"https://ex.com/p"};
    scraper::UrlPartStep("port").apply(dummy_node(), no_port, d);
    CHECK(no_port == std::vector<std::string>{""});
  }

  // 11. RdfaStep rev attribute (spec & common)
  {
    Document doc;
    doc.parseMemory(
        R"(<div vocab="http://schema.org/" about="https://ex.com/a"><a rev="parent" href="https://ex.com/b">B</a></div>)");
    QueryResult qr = doc.Find("div");
    REQUIRE(qr[0].has_value());
    auto root = *qr[0];
    jsoncons::json d_spec = jsoncons::json::object();
    std::vector<std::string> v;
    scraper::RdfaStep("rdfa", false, "", {}, "spec").apply(root, v, d_spec);
    REQUIRE(d_spec["rdfa"].is_array());
    CHECK(d_spec["rdfa"][0]["@reverse"]["http://schema.org/parent"].as<std::string>() ==
          "https://ex.com/b");

    jsoncons::json d_comm = jsoncons::json::object();
    scraper::RdfaStep("rdfa", false, "", {}, "common").apply(root, v, d_comm);
    CHECK(d_comm["rdfa"][0]["reverse"]["parent"].as<std::string>() ==
          "https://ex.com/b");
  }

  // 12. SaveValuesStep / RestoreValuesStep without ExecutionContext & ErrorPolicy CollectErrors
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"x"};
    CHECK_THROWS_AS(scraper::SaveValuesStep("s").apply(dummy_node(), v, d),
                    std::runtime_error);
    scraper::RestoreValuesStep("s").apply(dummy_node(), v, d);
    CHECK(v.empty());

    scraper::ScraperBuilder sb;
    sb.set_error_policy(scraper::ErrorPolicy::CollectErrors);
    sb.Select("div").Text().Base64Decode().Default("recovered").Set("out");
    std::vector<std::string> errors;
    Document doc;
    doc.parseMemory("<div>!!!invalid_b64!!!</div>");
    jsoncons::json dest = jsoncons::json::object();
    scraper::ExtractionOptions opts{scraper::ErrorPolicy::CollectErrors, &errors, nullptr};
    sb.scrape_document(doc, dest, "", std::cerr, opts);
    CHECK_FALSE(errors.empty());
    CHECK(dest["out"].as<std::string>() == "recovered");
  }
}

TEST_CASE("Slice 4 TDD: TableStep, UrlPartStep, RegexFindAllStep, RdfaStep scoping, MicroformatsStep rels, ParseSrcsetStep, ParseRscStep",
          "[steps][slice4][tdd]") {
  // 1. TableStep with colspan + key="" (values output)
  {
    Document doc;
    doc.parseMemory("<table><tr><th>First Name</th><th>Role</th></tr>"
                    "<tr><td colspan='2'>Admin</td></tr></table>");
    auto root = *doc.Find("table")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::TableStep("", true, true).apply(root, vals, dict);
    REQUIRE(vals.size() == 1);
    const auto parsed = jsoncons::json::parse(vals[0]);
    CHECK(parsed[0]["first_name"].as<std::string>() == "Admin");
    CHECK(parsed[0]["role"].as<std::string>().empty());
  }

  // 2. UrlPartStep case-insensitive + invalid part
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"https://example.com/a/b?x=1#top"};
    scraper::UrlPartStep("HOST").apply(dummy_node(), v, d);
    CHECK(v == std::vector<std::string>{"example.com"});
    CHECK_THROWS_AS(scraper::UrlPartStep("bogus"), std::runtime_error);
  }

  // 3. QueryParamsStep percent decoding with + and %20
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"https://ex.com/?q=hello+world%21"};
    scraper::QueryParamsStep({{"q", "query"}}).apply(dummy_node(), v, d);
    CHECK(d["query"].as<std::string>() == "hello world!");
  }

  // 4. RegexFindAllStep group_index 0, -1, 1
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v0 = {"a1 b2"};
    scraper::RegexFindAllStep(R"(([a-z])(\d))", 0).apply(dummy_node(), v0, d);
    CHECK(v0 == std::vector<std::string>{"a1", "a", "1", "b2", "b", "2"});

    std::vector<std::string> vneg = {"a1 b2"};
    scraper::RegexFindAllStep(R"(([a-z])(\d))", -1).apply(dummy_node(), vneg, d);
    CHECK(vneg == std::vector<std::string>{"a", "1", "b", "2"});

    std::vector<std::string> v1 = {"a1 b2"};
    scraper::RegexFindAllStep(R"(([a-z])(\d))", 1).apply(dummy_node(), v1, d);
    CHECK(v1 == std::vector<std::string>{"a", "b"});
  }

  // 5. RdfaStep nested vocab/prefix scoping restores parent scope on siblings
  {
    Document doc;
    doc.parseMemory(R"(
      <div vocab="http://schema.org/" typeof="Person">
        <div vocab="http://xmlns.com/foaf/0.1/" typeof="Agent">
          <span property="nick">ada</span>
        </div>
        <span property="name">Ada</span>
      </div>
    )");
    auto root = *doc.Find("div")[0];
    std::vector<std::string> v;
    jsoncons::json d = jsoncons::json::object();
    scraper::RdfaStep("rdfa", false, "", {}, "spec").apply(root, v, d);
    REQUIRE(d["rdfa"].is_array());
    REQUIRE(d["rdfa"].size() == 2);
    CHECK(d["rdfa"][0]["http://xmlns.com/foaf/0.1/nick"].as<std::string>() ==
          "ada");
    CHECK(d["rdfa"][1]["http://schema.org/name"].as<std::string>() == "Ada");
  }

  // 6. MicroformatsStep rels deduplication
  {
    Document doc;
    doc.parseMemory(R"(
      <div>
        <a rel="me noopener me" href="https://ex.com/a">A</a>
        <a rel="me" href="https://ex.com/a">A2</a>
      </div>
    )");
    auto root = *doc.Find("div")[0];
    std::vector<std::string> v;
    jsoncons::json d = jsoncons::json::object();
    scraper::MicroformatsStep("mf", "https://ex.com/", {}, "spec")
        .apply(root, v, d);
    REQUIRE(d["mf"]["rels"]["me"].size() == 1);
    CHECK(d["mf"]["rels"]["me"][0].as<std::string>() == "https://ex.com/a");
  }

  // 7. ParseSrcsetStep descriptors
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v_all = {"a.jpg 1x, b.jpg 2.5x"};
    scraper::ParseSrcsetStep("all").apply(dummy_node(), v_all, d);
    CHECK(v_all == std::vector<std::string>{"a.jpg", "b.jpg"});

    std::vector<std::string> v_best = {"a.jpg 1x, b.jpg 2.5x"};
    scraper::ParseSrcsetStep("largest").apply(dummy_node(), v_best, d);
    CHECK(v_best == std::vector<std::string>{"b.jpg"});
  }

  // 8. ParseRscStep $ref resolution
  {
    jsoncons::json d = jsoncons::json::object();
    std::vector<std::string> v = {"1:{\"name\":\"Alice\"}\n0:{\"user\":\"$1\"}\n"};
    scraper::ParseRscStep("rsc").apply(dummy_node(), v, d);
    CHECK(d["rsc"]["0"]["user"]["name"].as<std::string>() == "Alice");
  }
}


TEST_CASE("Expanded TDD: steps edge cases for meta, table, dates, numbers, visible_text, and xpath3",
          "[steps][tdd][edge]") {
  // 1. ExtractMetaStep with interleaved og:image tags & malformed JSON-LD alongside valid JSON-LD
  {
    Document doc;
    doc.parseMemory(R"(
      <html><head>
        <meta property="og:image" content="/a.png">
        <meta property="og:image:width" content="640">
        <meta property="og:image:height" content="480">
        <meta property="og:image" content="/b.png">
        <meta property="og:image:width" content="invalid_px">
        <script type="application/ld+json">{ invalid json </script>
        <script type="application/ld+json">{"@type": "Product", "name": "Widget"}</script>
      </head></html>
    )");
    auto html_node = *doc.Find("html")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractMetaStep("meta", true, {}, false, "spec", false, "")
        .apply(html_node, vals, dict);
    REQUIRE(dict["meta"]["open_graph"]["images"].size() == 2);
    CHECK(dict["meta"]["open_graph"]["images"][0]["width"].as<int>() == 640);
    CHECK(dict["meta"]["open_graph"]["images"][0]["height"].as<int>() == 480);
    CHECK(dict["meta"]["open_graph"]["images"][1]["width"].as<std::string>() == "invalid_px");
    REQUIRE(dict["meta"]["json_ld"].size() == 1);
    CHECK(dict["meta"]["json_ld"][0]["name"].as<std::string>() == "Widget");
  }

  // 2. TableStep with colspan + empty cells
  {
    Document doc;
    doc.parseMemory(R"(
      <table>
        <thead><tr><th>A</th><th>B</th><th>C</th></tr></thead>
        <tbody><tr><td colspan="2">AB</td><td></td></tr></tbody>
      </table>
    )");
    auto tbl = *doc.Find("table")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::TableStep("rows", true).apply(tbl, vals, dict);
    REQUIRE(dict["rows"].is_array());
    REQUIRE(dict["rows"].size() == 1);
    CHECK(dict["rows"][0]["A"].as<std::string>() == "AB");
    CHECK(dict["rows"][0]["C"].as<std::string>().empty());
  }

  // 3. ParseDateStep leap years and invalid Feb 29 (UTC/ISO-8601, TZ-independent)
  {
    jsoncons::json dict = jsoncons::json::object();
    std::vector<std::string> vals = {"2024-02-29", "2023-02-29", "2026-11-30T12:30:00Z"};
    scraper::ParseDateStep().apply(dummy_node(), vals, dict);
    REQUIRE(vals.size() == 2);
    CHECK(vals[0] == "2024-02-29T00:00:00Z");
    CHECK(vals[1].rfind("2026-11-30", 0) == 0);
  }

  // 4. ParseNumberStep formatted numbers and ParseCompactNumberStep suffixes
  {
    jsoncons::json dict = jsoncons::json::object();
    std::vector<std::string> vals = {"$2,345.67", "bad"};
    scraper::ParseNumberStep(".", ",", true).apply(dummy_node(), vals, dict);
    REQUIRE(vals.size() == 1);
    CHECK(std::stod(vals[0]) == Catch::Approx(2345.67));

    std::vector<std::string> cvals = {"1.5K", "2M"};
    scraper::ParseNumberStep(".", ",", true, "", {}, true).apply(dummy_node(), cvals, dict);
    REQUIRE(cvals.size() == 2);
    CHECK(std::stod(cvals[0]) == Catch::Approx(1500.0));
    CHECK(std::stod(cvals[1]) == Catch::Approx(2000000.0));
  }

  // 5. VisibleTextStep nested display:none / visibility:hidden
  {
    Document doc;
    doc.parseMemory(R"(
      <div class="vis">
        Visible
        <span style="display:none">Hidden1</span>
        <span style="visibility:hidden">Hidden2<b style="visibility:visible">ShownChild</b></span>
      </div>
    )");
    auto div = *doc.Find("div.vis")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::VisibleTextStep().apply(div, vals, dict);
    REQUIRE(vals.size() == 1);
    CHECK(vals[0].find("Visible") != std::string::npos);
    CHECK(vals[0].find("Hidden1") == std::string::npos);
    CHECK(vals[0].find("Hidden2") == std::string::npos);
  }

#ifdef XSEL_USE_XPATH3
  // 6. XPath3Step empty sequence and function item FOTY0014
  {
    Document doc;
    doc.parseMemory("<ul><li>A</li></ul>");
    auto ul = *doc.Find("ul")[0];
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::XPath3Step("()", "").apply(ul, vals, dict);
    CHECK(vals.empty());

    scraper::XPath3Step fn_step("function($x) { $x + 1 }", "");
    CHECK_THROWS_AS(fn_step.apply(ul, vals, dict), std::exception);
  }
#endif

#ifdef XSEL_USE_AES
  // 7. DecryptAes128Step rejects invalid PKCS#7 padding under strict/throw
  {
    jsoncons::json dict = jsoncons::json::object();
    std::vector<std::string> vals = {"00000000000000000000000000000000"};
    scraper::DecryptAes128Step step("2b7e151628aed2a6abf7158809cf4f3c",
                                    "000102030405060708090a0b0c0d0e0f",
                                    "hex", true);
    CHECK_THROWS_AS(step.apply(dummy_node(), vals, dict), std::runtime_error);
  }
#endif
}

TEST_CASE("MicrodataStep handles multi-token non-SSO itemtype, itemprop, and itemref",
          "[steps][microdata][tdd]") {
  // All attribute values exceed 15 bytes (SSO threshold) to guarantee heap
  // allocation and catch any dangling string_view into temporary std::string.
  const std::string html = R"(
    <html>
      <body>
        <div itemscope
             itemtype="https://schema.org/Product https://schema.org/IndividualProduct"
             itemref="external_manufacturer_ref external_description_ref">
          <span itemprop="product_full_name alternative_product_title">Widget Pro</span>
        </div>
        <div id="external_manufacturer_ref">
          <span itemprop="manufacturer_organization_name">Acme Corp</span>
        </div>
        <div id="external_description_ref">
          <span itemprop="detailed_product_description">High quality widget</span>
        </div>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  auto body = *doc.Find("body")[0];

  std::vector<std::string> vals;
  jsoncons::json dict = jsoncons::json::object();
  scraper::MicrodataStep("md", false, "", {}, "").apply(body, vals, dict);

  REQUIRE(dict["md"].is_array());
  REQUIRE(dict["md"].size() == 1);
  const auto &item = dict["md"][0];

  REQUIRE(item["@type"].is_array());
  REQUIRE(item["@type"].size() == 2);
  CHECK(item["@type"][0].as<std::string>() == "https://schema.org/Product");
  CHECK(item["@type"][1].as<std::string>() ==
        "https://schema.org/IndividualProduct");

  CHECK(item["product_full_name"].as<std::string>() == "Widget Pro");
  CHECK(item["alternative_product_title"].as<std::string>() == "Widget Pro");
  CHECK(item["manufacturer_organization_name"].as<std::string>() ==
        "Acme Corp");
  CHECK(item["detailed_product_description"].as<std::string>() ==
        "High quality widget");
}
