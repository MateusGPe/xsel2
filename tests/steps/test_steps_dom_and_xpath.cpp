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
  QueryResult root(doc.getNativeRoot());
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
      scraper::XPath3Step("map { 'k': 'v' }").apply(Node(doc.getNativeRoot()), vals, dict),
      lxml2::XPathTypeException);
  CHECK_THROWS_AS(
      scraper::XPath3Step("function($x) { $x }").apply(Node(doc.getNativeRoot()), vals, dict),
      lxml2::XPathTypeException);

  // Empty expression and invalid node are safe no-ops.
  vals = {"existing"};
  scraper::XPath3Step("").apply(Node(doc.getNativeRoot()), vals, dict);
  CHECK(vals == std::vector<std::string>{"existing"});
  scraper::XPath3Step(".//li").apply(Node(nullptr), vals, dict);
  CHECK(vals == std::vector<std::string>{"existing"});

  // Empty match appends nothing and preserves existing values.
  scraper::XPath3Step(".//nonexistent").apply(Node(doc.getNativeRoot()), vals, dict);
  CHECK(vals == std::vector<std::string>{"existing"});

  // Non-element nodes and missing attributes are skipped when attr is set.
  vals.clear();
  scraper::XPath3Step(".//li/text()", "data-id")
      .apply(Node(doc.getNativeRoot()), vals, dict);
  CHECK(vals.empty());

  Document partial_doc;
  REQUIRE(partial_doc.parseMemory(
      "<ul><li data-id='10'>A</li><li>B</li><li data-id=''>C</li></ul>"));
  scraper::XPath3Step(".//li", "data-id")
      .apply(Node(partial_doc.getNativeRoot()), vals, dict);
  CHECK(vals == std::vector<std::string>{"10", ""});
}
#endif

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

TEST_CASE("XPathStep and lxq::NodeType work across DOM backends") {
  Document doc;
  REQUIRE(doc.parseMemory(
      R"(<html><body><!--note--><div class="card"><a href="/a">Alpha</a><span>Beta</span></div></body></html>)"));
  auto root = doc.root();
  REQUIRE(root.has_value());
  CHECK(root->GetNodeType() == lxq::NodeType::Element);

  auto link = root->FindFirst("a");
  REQUIRE(link.has_value());
  CHECK(link->GetNodeType() == lxq::NodeType::Element);
  auto text = link->FirstChild();
  REQUIRE(text.has_value());
  CHECK(text->GetNodeType() == lxq::NodeType::Text);

  auto body = root->FindFirst("body");
  REQUIRE(body.has_value());
  auto comment = body->FirstChild();
  REQUIRE(comment.has_value());
  CHECK(comment->GetNodeType() == lxq::NodeType::Comment);

  jsoncons::json dict = jsoncons::json::object();
  std::vector<std::string> vals;
  scraper::XPathStep("//a").apply(*root, vals, dict);
  CHECK(vals == std::vector<std::string>{"Alpha"});

  vals.clear();
  scraper::XPathStep("//a", "href").apply(*root, vals, dict);
  CHECK(vals == std::vector<std::string>{"/a"});

  // Attribute extraction on non-element node yields nothing
  vals.clear();
  scraper::XPathStep("//a/text()", "href").apply(*root, vals, dict);
  CHECK(vals.empty());

  // Scalar XPath expressions (number, string, boolean)
  vals.clear();
  scraper::XPathStep("count(//a)").apply(*root, vals, dict);
  CHECK(vals == std::vector<std::string>{"1"});

  vals.clear();
  scraper::XPathStep("string(//a)").apply(*root, vals, dict);
  CHECK(vals == std::vector<std::string>{"Alpha"});

  vals.clear();
  scraper::XPathStep("boolean(//a)").apply(*root, vals, dict);
  CHECK(vals == std::vector<std::string>{"true"});

  // ExecutionContext metrics: empty expr, invalid node, miss, syntax error
  {
    scraper::ExtractionMetrics metrics;
    scraper::ExecutionContext ctx;
    ctx.metrics = &metrics;
    vals.clear();
    scraper::XPathStep("").apply(*root, vals, dict, ctx);
    CHECK(metrics.xpath_attempts == 0);

    scraper::XPathStep("//a").apply(Node(nullptr), vals, dict, ctx);
    CHECK(metrics.xpath_attempts == 1);
    CHECK(metrics.xpath_misses == 1);

    scraper::XPathStep("//nonexistent").apply(*root, vals, dict, ctx);
    CHECK(metrics.xpath_attempts == 2);
    CHECK(metrics.xpath_misses == 2);

    CHECK_THROWS(scraper::XPathStep("//[").apply(*root, vals, dict, ctx));
    CHECK(metrics.xpath_attempts == 3);
    CHECK(metrics.xpath_errors == 1);
  }

#if defined(XSEL_USE_XPATH3) && !defined(LXQ_BACKEND_LIBXML2)
  // Runtime XPath 3.1 type error (map item) must increment xpath_errors by exactly 1
  {
    scraper::ExtractionMetrics metrics;
    scraper::ExecutionContext ctx;
    ctx.metrics = &metrics;
    vals.clear();
    CHECK_THROWS_AS(
        scraper::XPathStep("map { 'a': 1 }").apply(*root, vals, dict, ctx),
        lxml2::XPathTypeException);
    CHECK(metrics.xpath_attempts == 1);
    CHECK(metrics.xpath_errors == 1);
  }
#endif
}

TEST_CASE("Wave 3 new steps: DOM navigation and extraction", "[steps][wave3]") {
  scraper::dsl::DslParser parser;

  SECTION("closest, parent, siblings via DSL") {
    const std::string html = R"(
      <div class="card" data-id="42">
        <div class="row">
          <span class="label">Price</span>
          <span class="val">$19.99</span>
          <span class="extra">In stock</span>
        </div>
      </div>
    )";
    const auto out =
        parser
            .parse(R"(
s = Scraper()
  .select('.label').closest('.card', attr='data-id').set('card_id')
  .select('.label').parent(attr='class').set('parent_class')
  .select('.label').siblings('.val', direction='next').set('next_val')
  .select('.extra').siblings(direction='prev').set('prev_all')
)")
            .at("s")
            .scrape_from_string(html);

    CHECK(out.at("card_id").as<std::string>() == "42");
    CHECK(out.at("parent_class").as<std::string>() == "row");
    CHECK(out.at("next_val").as<std::string>() == "$19.99");
    REQUIRE(out.at("prev_all").is_array());
    CHECK(out.at("prev_all").size() == 2);
  }

  SECTION("lists and headings via DSL") {
    const std::string html = R"(
      <article>
        <h1 id="intro">Introduction</h1>
        <p>Body</p>
        <h2 id="sub">Subsection</h2>
        <ul>
          <li>One</li>
          <li>Two<ul><li>Two.A</li><li>Two.B</li></ul></li>
        </ul>
      </article>
    )";
    const auto out =
        parser
            .parse(R"(
s = Scraper()
  .select('article').headings(key='toc')
  .select('article').lists(key='lists', nested=true)
)")
            .at("s")
            .scrape_from_string(html);

    REQUIRE(out.at("toc").size() == 2);
    CHECK(out.at("toc")[0].at("level").as<int>() == 1);
    CHECK(out.at("toc")[0].at("text").as<std::string>() == "Introduction");
    CHECK(out.at("toc")[0].at("id").as<std::string>() == "intro");
    CHECK(out.at("toc")[1].at("level").as<int>() == 2);

    REQUIRE(out.at("lists").size() == 1);
    CHECK(out.at("lists")[0][0].as<std::string>() == "One");
    CHECK(out.at("lists")[0][1].at("text").as<std::string>() == "Two");
    CHECK(out.at("lists")[0][1].at("items")[0].size() == 2);
  }

  SECTION("Hardening: HeadingsStep level validation and deep HTML safety") {
    CHECK_THROWS_AS(scraper::HeadingsStep("toc", 0, 6), std::invalid_argument);
    CHECK_THROWS_AS(scraper::HeadingsStep("toc", 4, 2), std::invalid_argument);
    CHECK_THROWS_AS(scraper::HeadingsStep("toc", 1, 7), std::invalid_argument);

    std::string deep_html = "<div>";
    for (int i = 0; i < 300; ++i) {
      deep_html += "<div>";
    }
    deep_html += "<h1>Deep</h1>";
    for (int i = 0; i < 300; ++i) {
      deep_html += "</div>";
    }
    deep_html += "</div>";

    scraper::dsl::DslParser parser;
    CHECK_NOTHROW(parser
                      .parse(R"(
s = Scraper()
  .select('body').headings(key='h').lists(key='l')
)")
                      .at("s")
                      .scrape_from_string(deep_html));
  }
}

TEST_CASE("parse_query_value_type and finalize_field_spec unify DOM option parsing",
          "[steps][dom]") {
  CHECK(scraper::parse_query_value_type("text") == scraper::QueryAllStep::Type::Text);
  CHECK(scraper::parse_query_value_type("Value.Text") == scraper::QueryAllStep::Type::Text);
  CHECK(scraper::parse_query_value_type("OwnText") == scraper::QueryAllStep::Type::OwnText);
  CHECK(scraper::parse_query_value_type("attr") == scraper::QueryAllStep::Type::Attribute);
  CHECK(scraper::parse_query_value_type("Value.ElementExists") ==
        scraper::QueryAllStep::Type::ElementExists);
  CHECK(scraper::parse_query_value_type("attr_exists") ==
        scraper::QueryAllStep::Type::AttributeExists);
  CHECK(scraper::parse_query_value_type("adjacent") ==
        scraper::QueryAllStep::Type::AdjacentText);
  CHECK_THROWS_AS(scraper::parse_query_value_type("bogus_type"), std::runtime_error);

  scraper::FieldSpec missing_sel;
  missing_sel.key = "title";
  CHECK_THROWS_AS(scraper::finalize_field_spec(missing_sel, false, false, false),
                  std::runtime_error);

  scraper::FieldSpec auto_attr;
  auto_attr.key = "href";
  auto_attr.selector_str = "a";
  auto_attr.attrs = {"href"};
  scraper::finalize_field_spec(auto_attr, true, false, true);
  CHECK(auto_attr.type == scraper::QueryAllStep::Type::Attribute);
}
