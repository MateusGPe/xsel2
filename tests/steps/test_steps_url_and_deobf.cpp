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
#include "scraper/steps/url_steps.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <lxml2-query.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "steps_test_helpers.hpp"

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

  SECTION("Direct URL steps: UrlPartStep, StripQueryStep, FilterUrlsStep, SlugifyStep edge cases") {
    jsoncons::json dict = jsoncons::json::object();

    // UrlPartStep: all 6 parts, case-insensitive name, invalid URI clears
    for (const auto &[part, expected] :
         std::vector<std::pair<std::string, std::string>>{
             {"SCHEME", "https"},
             {"Host", "example.com"},
             {"port", "8443"},
             {"path", "/a/b"},
             {"query", "k=1"},
             {"fragment", "sec"},
         }) {
      std::vector<std::string> v = {
          "https://user@example.com:8443/a/b?k=1#sec", "bad url"};
      scraper::UrlPartStep(part).apply(dummy_node(), v, dict);
      CHECK(v == std::vector<std::string>{expected, ""});
    }

    // QueryParamStep: missing key returns default, valueless key returns ""
    {
      std::vector<std::string> v = {
          "https://ex.com/?flag&k=a%20b", "https://ex.com/"};
      scraper::QueryParamStep("flag", "def").apply(dummy_node(), v, dict);
      CHECK(v == std::vector<std::string>{"", "def"});
    }

    // StripQueryStep: empty keep+drop strips entire query & '?',
    // combined keep+drop applies both, preserves #fragment, skips invalid URI
    {
      std::vector<std::string> v = {"https://ex.com/p?a=1&b=2#top"};
      scraper::StripQueryStep({}, {}).apply(dummy_node(), v, dict);
      CHECK(v == std::vector<std::string>{"https://ex.com/p#top"});

      v = {"https://ex.com/p?utm_a=1&utm_b=2&id=9#top", "has space?a=1"};
      scraper::StripQueryStep({"utm_*", "id"}, {"utm_b"})
          .apply(dummy_node(), v, dict);
      CHECK(v == std::vector<std::string>{
                     "https://ex.com/p?utm_a=1&id=9#top", "has space?a=1"});
    }

    // FilterUrlsStep: subdomain boundary, same_origin port mismatch, invalid same_origin_of
    {
      CHECK_THROWS_AS(
          scraper::FilterUrlsStep({}, {}, {}, "/relative/only"),
          std::invalid_argument);
      std::vector<std::string> v = {
          "https://sub.example.com/1",
          "https://notexample.com/2",
          "https://example.com:8443/3",
          "/rel",
      };
      scraper::FilterUrlsStep({"example.com"}, {}, {"https"})
          .apply(dummy_node(), v, dict);
      CHECK(v == std::vector<std::string>{"https://sub.example.com/1",
                                          "https://example.com:8443/3"});

      scraper::FilterUrlsStep({}, {}, {}, "https://example.com/root")
          .apply(dummy_node(), v, dict);
      CHECK(v.empty());
    }

    // SlugifyStep: max_len trims cleanly without trailing separator
    {
      std::vector<std::string> v = {"---Hello, World!---", "   "};
      scraper::SlugifyStep("_", 6).apply(dummy_node(), v, dict);
      CHECK(v == std::vector<std::string>{"hello", ""});
    }
  }
}

TEST_CASE("Wave 1 new steps: URLs, Regex/AC, Text/Crypto", "[steps][wave1]") {
  jsoncons::json dict = jsoncons::json::object();

  SECTION("URL encode, decode, set_query_param, merge_query_params, normalize_url") {
    std::vector<std::string> v = {"hello world & more!"};
    scraper::UrlEncodeStep(false).apply(dummy_node(), v, dict);
    CHECK(v == std::vector<std::string>{"hello%20world%20%26%20more%21"});
    scraper::UrlDecodeStep(false).apply(dummy_node(), v, dict);
    CHECK(v == std::vector<std::string>{"hello world & more!"});

    std::vector<std::string> plus = {"a+b%20c"};
    scraper::UrlDecodeStep(true).apply(dummy_node(), plus, dict);
    CHECK(plus == std::vector<std::string>{"a b c"});

    std::vector<std::string> urls = {"https://ex.com/search?q=old&lang=en"};
    scraper::SetQueryParamStep("q", "new value").apply(dummy_node(), urls, dict);
    CHECK(urls == std::vector<std::string>{"https://ex.com/search?q=new%20value&lang=en"});

    scraper::MergeQueryParamsStep({{"page", "2"}, {"lang", "pt"}})
        .apply(dummy_node(), urls, dict);
    CHECK(urls == std::vector<std::string>{
                      "https://ex.com/search?q=new%20value&lang=pt&page=2"});

    std::vector<std::string> dirty = {"HTTPS://Example.COM:443/a/b/../c/?z=1&a=2#frag"};
    scraper::NormalizeUrlStep(true, true, true).apply(dummy_node(), dirty, dict);
    CHECK(dirty == std::vector<std::string>{"https://example.com/a/c/?a=2&z=1"});
  }

  SECTION("RegexSplit, RegexCount, FilterAll") {
    std::vector<std::string> v = {"a,  b,,c"};
    scraper::RegexSplitStep(R"(,\s*)", false).apply(dummy_node(), v, dict);
    CHECK(v == std::vector<std::string>{"a", "b", "c"});

    std::vector<std::string> c = {"foo 12 bar 345", "none"};
    scraper::RegexCountStep(R"(\d+)", std::nullopt, "num_count")
        .apply(dummy_node(), c, dict);
    CHECK(dict["num_count"].as<uint64_t>() == 2);

    std::vector<std::string> c2 = {"x1y2z3"};
    scraper::RegexCountStep(R"(\d)").apply(dummy_node(), c2, dict);
    CHECK(c2 == std::vector<std::string>{"3"});

    std::vector<std::string> items = {"apple banana cherry", "apple cherry", "banana"};
    scraper::FilterAllStep({"apple", "cherry"}).apply(dummy_node(), items, dict);
    CHECK(items == std::vector<std::string>{"apple banana cherry", "apple cherry"});
  }

  SECTION("Truncate, StripControlChars, HexEncode, HexDecode, HmacSha256") {
    std::vector<std::string> t = {"héllo wörld", "short"};
    scraper::TruncateStep(5, "...").apply(dummy_node(), t, dict);
    CHECK(t == std::vector<std::string>{"héllo...", "short"});

    std::vector<std::string> ctrl = {"abc\x01\x02\ndef\u200Bghi"};
    scraper::StripControlCharsStep(true).apply(dummy_node(), ctrl, dict);
    CHECK(ctrl == std::vector<std::string>{"abc\ndefghi"});

    std::vector<std::string> hex = {"Hi!"};
    scraper::HexEncodeStep().apply(dummy_node(), hex, dict);
    CHECK(hex == std::vector<std::string>{"486921"});
    scraper::HexDecodeStep(true).apply(dummy_node(), hex, dict);
    CHECK(hex == std::vector<std::string>{"Hi!"});

    // RFC 4231 Test Case 2: key = "Jefe", data = "what do ya want for nothing?"
    std::vector<std::string> mac = {"what do ya want for nothing?"};
    scraper::HmacSha256Step("Jefe").apply(dummy_node(), mac, dict);
    CHECK(mac == std::vector<std::string>{
                     "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"});
  }

  SECTION("Hardening: Query param dedup, default ports, RegexSplit zero-width") {
    std::vector<std::string> urls = {"https://example.com/p?a=1&b=2&a=9"};
    scraper::SetQueryParamStep("a", "3").apply(dummy_node(), urls, dict);
    CHECK(urls == std::vector<std::string>{"https://example.com/p?a=3&b=2"});

    std::vector<std::string> norm_urls = {
        "ws://example.com:80/chat", "wss://example.com:443/chat",
        "ftp://example.com:21/files"};
    scraper::NormalizeUrlStep(true, true, true)
        .apply(dummy_node(), norm_urls, dict);
    CHECK(norm_urls == std::vector<std::string>{
                           "ws://example.com/chat",
                           "wss://example.com/chat",
                           "ftp://example.com/files"});

    // Zero-width match (\b) must not drop characters when keep_empty=false
    std::vector<std::string> zw = {"ab"};
    scraper::RegexSplitStep(R"(\b)", false).apply(dummy_node(), zw, dict);
    CHECK(zw == std::vector<std::string>{"ab"});
  }
}
