#include "scraper/dsl_parser.hpp"
#include "scraper/dsl/value.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

TEST_CASE("DslParser supports variables, :=, grouped chains, and dict steps",
          "[dsl]") {
  const std::string dsl = R"(
    # Hash comment
    // Slash comment
    let sel = "div.card";

    cards := Scraper()
      .select(sel, "cards")
      .(
        .find(".title", Value.Text).trim().set("title")
        .find(".tag", Value.Text).set("tags")
        .rename_keys(["title", "heading"])
        .merge_keys(["heading", "tags"], "summary")
      )
      .sort_array(true);
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("cards"));

  const std::string html = R"(
    <div class="card">
      <span class="title">  Alpha  </span>
      <span class="tag">t1</span>
    </div>
    <div class="card">
      <span class="title">  Beta  </span>
      <span class="tag">t2</span>
    </div>
  )";

  const auto res = scrapers["cards"].scrape_from_string(html);
  REQUIRE(res["cards"].is_array());
  REQUIRE(res["cards"].size() == 2);
  REQUIRE(res["cards"][0]["summary"].is_array());
  CHECK(res["cards"][0]["summary"][0].as<std::string>() == "Alpha");
  CHECK(res["cards"][0]["summary"][1].as<std::string>() == "t1");
  CHECK(res["cards"][1]["summary"][0].as<std::string>() == "Beta");
}

TEST_CASE("DslParser supports syntax sugar: pipes, arrows, blocks, kwargs, objects, and interpolation",
          "[dsl][sugar]") {
  const std::string dsl = R"(
    let role = "admin"
    let tag_sel = ".tag"

    # Colon declaration + select block + pipe + arrow + interpolation + kwargs + object literal
    user: Scraper()
      |> select("h1") {
           text() |> squish() -> "title"
         }
      |> select("body") {
           find_all("${tag_sel}", Value.Text) |> trim() >> "tags"
         }
      |> select("script#cfg") {
           text()
           |> json_parse("cfg", allow_comments=true, allow_trailing_comma=true)
           |> cast_keys({"weight": "float"})
         }
      |> rename_keys({"title": "heading", "role_src": "${role}", "esc_src": "\${role}"})
      |> json_schema({
           type: "object",
           required: ["heading", "cfg"]
         })
  )";

  const std::string html = R"(
    <html><body>
      <h1>  Hello World  </h1>
      <span class="tag">c++</span>
      <span class="tag">json</span>
      <script id="cfg">{ /* c */ "active": true, "weight": "1.5", "role_src": 1, "esc_src": 2, }</script>
    </body></html>
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("user"));

  const auto out = scrapers.at("user").scrape_from_string(html);
  CHECK(out["heading"].as<std::string>() == "Hello World");
  REQUIRE(out["tags"].is_array());
  CHECK(out["tags"].size() == 2);
  CHECK(out["cfg"]["active"].as<bool>() == true);
  CHECK(out["cfg"]["weight"].as<double>() == 1.5);
  CHECK(out["cfg"]["admin"].as<int>() == 1);
  CHECK(out["cfg"]["${role}"].as<int>() == 2);
}

TEST_CASE("DslParser supports long aliases for squish and js_block(s)",
          "[dsl][aliases]") {
  const std::string dsl = R"(
    s = Scraper()
      |> select("h1") { text() |> normalize_whitespace() -> "title" }
      |> select("script#one") { text() |> extract_js_block("data = ") |> parse_js("one") }
      |> select("script#two") { text() |> extract_js_blocks(["app.a", "app.b"]) }
  )";
  const std::string html = R"(
    <h1>  Hello   World  </h1>
    <script id="one">var data = {"ok": true};</script>
    <script id="two">app.a = {"x": 1}; app.b = {"y": 2};</script>
  )";
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  const auto out = scrapers.at("s").scrape_from_string(html);
  CHECK(out["title"].as<std::string>() == "Hello World");
  CHECK(out["one"]["ok"].as<bool>() == true);
  CHECK(out["app"]["a"]["x"].as<int>() == 1);
  CHECK(out["app"]["b"]["y"].as<int>() == 2);
}

TEST_CASE("DslParser supports universal idioms: |, $, @, ??, [i], as, paren-free steps, and plain-English aliases",
          "[dsl][sugar]") {
  const std::string dsl = R"dsl(
    product: Scraper()
      | $("h1") { text | clean as "title" }
      | $ "a.docs" { @href | prepend("https://example.com") -> "manual_url" }
      | $(".price") { text | extract("([0-9]+\\.[0-9]+)", 1) ?? "0.00" -> "price" }
      | $("body") {
          find_all(".missing", text) ?? "N/A" as("fallback")
          | find_all(".tag", text) | strip | dedup | limit(2) -> "tags"
          | find_all("li.spec", text) | strip | [0] -> "first_spec"
          | find_all("li.spec", text) | strip | [-1] -> "last_spec"
          | find_all("p.note", text) | grep("keep") | sub("keep:", "") | strip -> "notes"
        }
      | $("script#cfg") { text | json("cfg", allow_comments=true) }
      | $("script#js") { text | json("js_cfg", lenient=true) }
  )dsl";

  const std::string html = R"(
    <html><body>
      <h1>  Hello   World  </h1>
      <a class="docs" href="/guide">Guide</a>
      <span class="price">USD 19.99</span>
      <span class="tag">  c++ </span>
      <span class="tag">c++</span>
      <span class="tag">dsl</span>
      <span class="tag">extra</span>
      <ul>
        <li class="spec">  fast  </li>
        <li class="spec">  light  </li>
        <li class="spec">  typed  </li>
      </ul>
      <p class="note">drop me</p>
      <p class="note">keep:ok</p>
      <script id="cfg">{ /* ok */ "v": 2 }</script>
      <script id="js">{ unquoted: 'yes', items: [1, 2,], }</script>
    </body></html>
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("product"));

  const auto out = scrapers.at("product").scrape_from_string(html);
  CHECK(out["title"].as<std::string>() == "Hello World");
  CHECK(out["manual_url"].as<std::string>() == "https://example.com/guide");
  CHECK(out["price"].as<std::string>() == "19.99");
  CHECK(out["fallback"].as<std::string>() == "N/A");
  REQUIRE(out["tags"].is_array());
  REQUIRE(out["tags"].size() == 2);
  CHECK(out["tags"][0].as<std::string>() == "c++");
  CHECK(out["tags"][1].as<std::string>() == "dsl");
  CHECK(out["first_spec"].as<std::string>() == "fast");
  CHECK(out["last_spec"].as<std::string>() == "typed");
  CHECK(out["notes"].as<std::string>() == "ok");
  CHECK(out["cfg"]["v"].as<int>() == 2);
  CHECK(out["js_cfg"]["unquoted"].as<std::string>() == "yes");
  REQUIRE(out["js_cfg"]["items"].is_array());
  CHECK(out["js_cfg"]["items"].size() == 2);
}

TEST_CASE("DslParser validates new sugar edge cases and errors", "[dsl][sugar]") {
  scraper::dsl::DslParser parser;
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("h1") { text ? "x" };)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("li") { text | [-2] };)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | select;)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("li").nth(-1);)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("li").nth("12abc");)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("li").slice(-1, 2);)"),
                  std::runtime_error);
}

TEST_CASE("DslParser comments, interpolation, redeclaration, and multiline literals",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;
  const std::string html = "<html><body><h1>Hello</h1></body></html>";

  SECTION("unterminated block comment runs to EOF") {
    auto scrapers = parser.parse(
        "s = Scraper().select('h1').text().set('t')\n/* unterminated");
    const auto out = scrapers.at("s").scrape_from_string(html);
    CHECK(out["t"].as<std::string>() == "Hello");
  }

  SECTION("escaped interpolation, list/object interpolation, and let overwrite") {
    const auto out1 = parser.parse(R"(
      let key = "X";
      s = Scraper().select('h1').text().set('a\${key}')
    )").at("s").scrape_from_string(html);
    CHECK(out1.contains("a${key}"));
    CHECK(out1["a${key}"].as<std::string>() == "Hello");

    const auto out2 = parser.parse(R"(
      let xs = ['a', 'b']
      let obj = {k: 1}
      s = Scraper().select('h1').text().set('${xs}').select('h1').text().set('${obj}')
    )").at("s").scrape_from_string(html);
    CHECK(out2.contains("<list>"));
    CHECK(out2.contains("<object>"));

    const auto out3 = parser.parse(R"(
      let sel = 'h1'
      let sel = 'body'
      s = Scraper().select(sel).find('h1').set('t')
    )").at("s").scrape_from_string(html);
    CHECK(out3["t"].as<std::string>() == "Hello");
  }

  SECTION("unterminated interpolation throws") {
    CHECK_THROWS_AS(
        parser.parse("s = Scraper().select('h1').text().set('${missing')"),
        std::runtime_error);
  }

  SECTION("multiline literal and multiline jmespath") {
    const auto out1 = parser.parse(
        "s = Scraper().select('h1').text().replace('Hello', 'A\nB').set('t')")
                          .at("s")
                          .scrape_from_string(html);
    CHECK(out1["t"].as<std::string>() == "A\nB");

    const auto out2 = parser.parse(
        "s = Scraper().select('h1').text().set('name')\n"
        ".jmespath(\"{\n  title: name\n}\")")
                          .at("s")
                          .scrape_from_string(html);
    REQUIRE(out2.contains("title"));
    CHECK(out2["title"].as<std::string>() == "Hello");
  }

  SECTION("declaration operators, ScraperPy alias, and scraper redefinition") {
    for (const char *op : {"=", ":", ":="}) {
      auto s = parser.parse(std::string("s ") + op + " Scraper().select('h1').text().set('t')");
      CHECK(s.at("s").scrape_from_string(html)["t"].as<std::string>() == "Hello");
    }

    auto py_alias = parser.parse("s = ScraperPy().select('h1').text().set('t')");
    CHECK(py_alias.at("s").scrape_from_string(html)["t"].as<std::string>() == "Hello");

    auto dot_shorthand = parser.parse("s = .select('h1').text().set('t')");
    CHECK(dot_shorthand.at("s").scrape_from_string(html)["t"].as<std::string>() == "Hello");

    auto omitted_op = parser.parse("s Scraper().select('h1').text().set('t')");
    CHECK(omitted_op.at("s").scrape_from_string(html)["t"].as<std::string>() == "Hello");

    CHECK_THROWS_AS(parser.parse("s Scrapper().select('h1').text().set('t')"),
                    std::runtime_error);

    auto redef = parser.parse(
        "s = Scraper().select('h1').text().set('a')\n"
        "s = Scraper().select('h1').text().set('b')");
    const auto out = redef.at("s").scrape_from_string(html);
    CHECK(out.contains("b"));
    CHECK_FALSE(out.contains("a"));
  }
}

TEST_CASE("DslParser pipe equivalence, sugar forms, and string escapes",
          "[dsl][sugar][edge]") {
  scraper::dsl::DslParser parser;
  const std::string html =
      "<html><body><h1>  x  </h1><img data-src='/big'><ul><li>a</li><li>b</li></ul></body></html>";

  const auto r1 = parser.parse("s = Scraper().select('h1') | text() | squish() | set('t')")
                      .at("s").scrape_from_string(html);
  const auto r2 = parser.parse("s = Scraper().select('h1') |> text() |> squish() |> set('t')")
                      .at("s").scrape_from_string(html);
  const auto r3 = parser.parse("s = Scraper().select('h1') { text | squish -> 't' }")
                      .at("s").scrape_from_string(html);
  const auto r4 = parser.parse("s = Scraper().select('h1').(.text() .squish() .set('t'))")
                      .at("s").scrape_from_string(html);
  CHECK(r1 == r2);
  CHECK(r1 == r3);
  CHECK(r1 == r4);
  CHECK(r1["t"].as<std::string>() == "x");

  const auto dollar1 = parser.parse("s = Scraper().$('h1') { text | squish -> 't' }")
                           .at("s").scrape_from_string(html);
  const auto dollar2 = parser.parse("s = Scraper().$ 'h1' { text | squish -> 't' }")
                           .at("s").scrape_from_string(html);
  CHECK(dollar1 == dollar2);
  CHECK(dollar1["t"].as<std::string>() == "x");

  const auto attr_sugar = parser.parse(R"(s = Scraper().select('img').@"data-src".set('t'))")
                              .at("s").scrape_from_string(html);
  CHECK(attr_sugar["t"].as<std::string>() == "/big");

  const auto last_sugar = parser.parse("s = Scraper().select('ul').find_all('li').[-1].set('t')")
                              .at("s").scrape_from_string(html);
  CHECK(last_sugar["t"].as<std::string>() == "b");

  const auto unknown_esc = parser.parse(R"(s = Scraper().select('h1').text().squish().set('a\zb'))")
                               .at("s").scrape_from_string(html);
  CHECK(unknown_esc.contains("azb"));
  CHECK(unknown_esc["azb"].as<std::string>() == "x");
}

TEST_CASE("Slice 5 TDD: DslValue formatting, Lexer slicing, brace subchains, and zero-arg steps",
          "[dsl][slice5][tdd]") {
  // DslValue formatting
  CHECK(scraper::dsl::DslValue(3.5).to_string() == "3.5");
  CHECK(scraper::dsl::as_str(scraper::dsl::DslValue(2.25)) == "2.25");
  CHECK(scraper::dsl::as_str(scraper::dsl::DslValue(42)) == "42");
  CHECK(scraper::dsl::as_str(scraper::dsl::DslValue(true)) == "true");
  CHECK(scraper::dsl::as_str(scraper::dsl::DslValue()) == "null");

  // Lexer number & identifier slicing
  scraper::dsl::Lexer lex("-12.5e+2 Value.OwnText let true null");
  const auto t1 = lex.next_token();
  CHECK(t1.type == scraper::dsl::Token::Type::FLOAT);
  CHECK(t1.value == "-12.5e+2");
  const auto t2 = lex.next_token();
  CHECK(t2.type == scraper::dsl::Token::Type::IDENTIFIER);
  CHECK(t2.value == "Value.OwnText");
  CHECK(lex.next_token().type == scraper::dsl::Token::Type::LET);
  CHECK(lex.next_token().type == scraper::dsl::Token::Type::BOOL);
  CHECK(lex.next_token().type == scraper::dsl::Token::Type::NULL_LIT);

  // Brace subchains & string interpolation & zero-arg steps
  scraper::dsl::DslParser parser;
  auto s = parser.parse(R"(
    let tag = "h1";
    pipe clean { trim() | lower() };
    s = Scraper()
      | $("${tag}") {
          when_exists(".sub") { find(".sub") -> "sub" }
          | unless_exists(".nope") { text() | use(clean) -> "title" }
        }
      | finalize { flatten() };
  )");
  const auto out = s.at("s").scrape_from_string(
      "<h1>  HELLO  <span class='sub'>world</span></h1>");
  CHECK(out["title"].as<std::string>() == "hello  world");
  CHECK(out["sub"].as<std::string>() == "world");
}
