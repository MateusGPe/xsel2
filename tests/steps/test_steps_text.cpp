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
#include "steps_test_helpers.hpp"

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

TEST_CASE("ReverseTextStep handles empty, single char, and 4-byte emoji") {
  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals = {"", "x", "a😀b"};
  scraper::ReverseTextStep().apply(dummy_node(), vals, dict);
  CHECK(vals[0] == "");
  CHECK(vals[1] == "x");
  CHECK(vals[2] == "b😀a");
}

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

  SECTION("fuzzy_filter and similarity perform Unicode case folding when case_sensitive=false") {
    const auto sim_ci = parser.parse("s = Scraper().select('h1').text().similarity('CAF\xC3\x89', key='score')")
                            .at("s").scrape_from_string("<h1>Caf\xC3\xA9</h1>");
    REQUIRE(sim_ci["score"].is_double());
    CHECK(sim_ci["score"].as<double>() == Catch::Approx(1.0));

    const auto sim_cs = parser.parse("s = Scraper().select('h1').text().similarity('CAF\xC3\x89', case_sensitive=true, key='score')")
                            .at("s").scrape_from_string("<h1>Caf\xC3\xA9</h1>");
    REQUIRE(sim_cs["score"].is_double());
    CHECK(sim_cs["score"].as<double>() < 1.0);

    const auto ff = parser.parse("s = Scraper().select('ul').find_all('li', 'text').fuzzy_filter('STRASSE', threshold=0.95).set('m')")
                        .at("s").scrape_from_string("<ul><li>Stra\xC3\x9F" "e</li><li>Other</li></ul>");
    REQUIRE(ff["m"].is_string());
    CHECK(ff["m"].as<std::string>() == "Stra\xC3\x9F" "e");
  }
}
