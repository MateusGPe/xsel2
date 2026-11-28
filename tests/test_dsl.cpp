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

TEST_CASE("DslParser reports syntax, method, and file errors", "[dsl]") {
  scraper::dsl::DslParser parser;

  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().unknown_method();)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("unterminated);)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().rename_keys(["only_one"]);)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse_file("/nonexistent/path/to/scrapers.dsl"),
                  std::runtime_error);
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

TEST_CASE("DslParser rejects invalid kwargs and undefined interpolation variables",
          "[dsl][sugar]") {
  scraper::dsl::DslParser parser;
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("h1", key="a", "b");)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("h1", key="a", key="b");)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper().select("${missing_var}");)"),
                  std::runtime_error);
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

TEST_CASE("DslParser executes Tier 1 steps and aliases", "[dsl][tier1]") {
  const std::string dsl = R"(
    product = Scraper()
      | $(".price")  { text | parse_number(key="price") }
      | $(".qty")    { text | set("qty", type="int") }
      | $("a.buy")   { @href | resolve_url("https://example.com/shop/") | strip_query(["id"]) -> "url" }
      | $(".title")  { text | replace({"Pro": "Professional", "Edition": "Ed."}) | slugify() -> "slug" }
      | $(".tags")   { text | extract_many(["USB-C", "4K"], unique=true) | sort() -> "tags" }
      | $(".badge")  { text | default("Standard") -> "badge" }
      | $(".id_src") { text | hash("sha256") -> "id_hash" }
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("product"));

  const std::string html = R"(
    <div class="p">
      <span class="price">$49.50</span>
      <span class="qty">3</span>
      <a class="buy" href="../item?id=77&utm_medium=email">Go</a>
      <h1 class="title">Pro Audio Edition</h1>
      <p class="tags">4K HDR with USB-C</p>
      <span class="badge">   </span>
      <span class="id_src">abc</span>
    </div>
  )";

  const auto res = scrapers["product"].scrape_from_string(html);
  CHECK(std::abs(res["price"].as<double>() - 49.5) < 1e-6);
  CHECK(res["qty"].as<int64_t>() == 3);
  CHECK(res["url"].as<std::string>() == "https://example.com/item?id=77");
  CHECK(res["slug"].as<std::string>() == "professional-audio-ed");
  REQUIRE(res["tags"].is_array());
  CHECK(res["tags"][0].as<std::string>() == "4K");
  CHECK(res["tags"][1].as<std::string>() == "USB-C");
  CHECK(res["badge"].as<std::string>() == "Standard");
  CHECK(res["id_hash"].as<std::string>() ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("DslParser executes Tier 2 steps", "[dsl][tier2]") {
  const std::string dsl = R"DSL(
    page = Scraper()
      | $("head") { extract_meta("meta") }
      | $("#main") { xpath(".//span[@class='sku']/text()") -> "sku" }
      | $("table") { table(key="rows", header=true, normalize_headers=true) }
      | $("dl.specs") { dl(key="dl_specs", normalize_keys=true) }
      | $("form#login") { forms(key="login_forms", include_hidden=true, base_url="https://example.com") }
      | $("body") { microdata(key="micro") }
      | $("html") { extract_links(key="links_info", base_url="https://example.com") }
      | $("body") { extract_media(key="media_info", base_url="https://example.com") }
      | $("html") { readability(key="article", include_headings=true) }
      | $(".pub") { text | parse_date(output="iso", key="published_iso") }
      | $(".word") { text | unicode_normalize("NFD") | strip_accents() -> "plain" }
      | $(".cand") { find_all("li", "text") | fuzzy_filter("Apple", threshold=0.8) -> "matches" }
  )DSL";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("page"));

  const std::string html = R"(
    <html>
      <head><title>Store</title><meta name="author" content="Ada"></head>
      <body>
        <div id="main"><span class="sku">SKU-42</span></div>
        <table><tr><th>Key Name</th><th>Val</th></tr><tr><td>A</td><td>1</td></tr></table>
        <dl class="specs"><dt>OS Name</dt><dd>Linux</dd><dt>Tags</dt><dd>fast</dd><dd>native</dd></dl>
        <form id="login" action="/auth" method="post"><input type="hidden" name="t" value="1"/><input type="text" name="user"/></form>
        <div itemscope itemtype="https://schema.org/Thing"><span itemprop="name">Gadget</span></div>
        <a href="/next" rel="next">Next</a>
        <img src="/pic.png" alt="Pic" srcset="/pic-2x.png 2x" />
        <article><h1>Main Story</h1><p>This is a sufficiently long paragraph with real article content for readability scoring.</p></article>
        <span class="pub">2026-11-19</span>
        <span class="word">São Paulo</span>
        <ul class="cand"><li>Apple</li><li>Apply</li><li>Banana</li></ul>
      </body>
    </html>
  )";

  const auto res = scrapers["page"].scrape_from_string(html);
  CHECK(res["meta"]["title"].as<std::string>() == "Store");
  CHECK(res["meta"]["author"].as<std::string>() == "Ada");
  CHECK(res["sku"].as<std::string>() == "SKU-42");
  CHECK(res["dl_specs"]["os_name"].as<std::string>() == "Linux");
  REQUIRE(res["dl_specs"]["tags"].is_array());
  CHECK(res["dl_specs"]["tags"].size() == 2);
  REQUIRE(res["login_forms"].is_array());
  CHECK(res["login_forms"][0]["action"].as<std::string>() == "https://example.com/auth");
  CHECK(res["login_forms"][0]["fields"].size() == 2);
  REQUIRE(res["micro"].is_array());
  CHECK(res["micro"][0]["name"].as<std::string>() == "Gadget");
  CHECK(res["links_info"]["pagination"]["next"].as<std::string>() == "https://example.com/next");
  REQUIRE(res["media_info"].is_array());
  CHECK(res["media_info"][0]["src"].as<std::string>() == "https://example.com/pic.png");
  CHECK(res["article"]["title"].as<std::string>() == "Main Story");
  CHECK(res["article"]["word_count"].as<int64_t>() >= 10);

#ifdef XSEL_USE_XPATH3
  const std::string dsl_xpath3 = R"DSL(
    page = Scraper()
      | $("#main") { xpath3("string-join(.//span/text(), ',')") -> "skus" }
      | $("#main") { xpath3(".//span", "data-id") -> "ids" }
  )DSL";
  auto scrapers3 = parser.parse(dsl_xpath3);
  const auto res3 = scrapers3["page"].scrape_from_string(
      "<div id='main'><span data-id='1'>A</span><span data-id='2'>B</span></div>");
  CHECK(res3["skus"].as<std::string>() == "A,B");
  REQUIRE(res3["ids"].is_array());
  CHECK(res3["ids"].size() == 2);
  CHECK(res3["ids"][0].as<std::string>() == "1");
  CHECK(res3["ids"][1].as<std::string>() == "2");
  CHECK_THROWS(parser.parse(R"DSL(
    bad = Scraper() | $("#main") { xpath3("///invalid[[[") -> "x" }
  )DSL"));
#endif
  CHECK(res["rows"][0]["key_name"].as<std::string>() == "A");
  CHECK(res["published_iso"].as<std::string>() == "2026-11-19T00:00:00Z");
  CHECK(res["plain"].as<std::string>() == "Sao Paulo");
  REQUIRE(res["matches"].is_array());
  CHECK(res["matches"].size() == 2);
}

TEST_CASE("DslValue guards against non-finite/out-of-range doubles and invalid coercions",
          "[dsl][value][edge]") {
  using scraper::dsl::DslValue;
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::numeric_limits<double>::quiet_NaN())),
                  std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::numeric_limits<double>::infinity())),
                  std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(1e20)), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(-1e20)), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::string("12x"))), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::string(""))), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_int(DslValue(std::string("99999999999999999999"))),
                  std::runtime_error);

  CHECK_THROWS_AS(scraper::dsl::as_bool(DslValue(std::string("maybe"))), std::runtime_error);
  CHECK_THROWS_AS(scraper::dsl::as_non_negative_size(DslValue(-1), "nth"),
                  std::runtime_error);
}

TEST_CASE("DslParser rejects malformed syntax, interpolation errors, and excessive depth",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;

  // Unterminated string & trailing backslash
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("h1") { text -> "unterminated };)"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse("s = Scraper() | $(\"h1\\"), std::runtime_error);

  // Unknown character
  CHECK_THROWS_AS(parser.parse(R"(s = Scraper() | $("h1") ~ text;)"),
                  std::runtime_error);

  // Duplicate keyword arg & positional after keyword
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | set(key="a", key="b") };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | replace(old="a", "b") };)"),
      std::runtime_error);

  // Interpolation errors & escaped \$
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text -> "${missing}" };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text -> "${unterm" };)"),
      std::runtime_error);
  const auto escaped = parser.parse(
      R"(s = Scraper() | $("h1") { text -> "\${literal}" };)");
  REQUIRE(escaped.contains("s"));

  // Non-finite float literal & unknown step
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | fuzzy_filter("a", threshold=1e999) };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | nonexistent_step() };)"),
      std::runtime_error);

  // Excessive nesting depth
  std::string deep = "s = Scraper() | $(\"h1\") { text | filter(";
  for (int i = 0; i < 80; ++i) deep += "[";
  deep += "\"a\"";
  for (int i = 0; i < 80; ++i) deep += "]";
  deep += ") };";
  CHECK_THROWS_AS(parser.parse(deep), std::runtime_error);
}

TEST_CASE("Hardening: DSL scientific notation and strict argument validation",
          "[dsl][hardening]") {
  scraper::dsl::DslParser parser;

  // Scientific notation floats work and overflowing exponents throw
  auto sci = parser.parse(
      R"(s = Scraper() | $("li") { find_all("span", text) | fuzzy_filter("Apple", threshold=1.5e-1) -> "m" };)");
  REQUIRE(sci.contains("s"));
  const auto sci_res = sci.at("s").scrape_from_string("<li><span>Apple</span></li>");
  CHECK(sci_res["m"].as<std::string>() == "Apple");

  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | fuzzy_filter("a", threshold=1e999) };)"),
      std::runtime_error);

  // Reject unknown keyword args, extra positional args, duplicate positional+kwarg, and bad cast_keys types
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | fuzzy_filter("a", bogus=1) };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text | trim("extra") };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | select("h1", selector="h2") { text -> "t" };)"),
      std::runtime_error);
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("h1") { text -> "a" } | cast_keys({a: 123});)"),
      std::runtime_error);
}

TEST_CASE("Phase 1 DSL: fields, find_first, try_find, attr fallback, tee, save/restore, map_values, query_params, js_blocks aliases, coalesce_keys",
          "[dsl][phase1]") {
  const std::string dsl = R"DSL(
    p1 := Scraper()
      .select("html") {
        fields({
          title: "h1",
          cover: { sel: "img.hero", attr: ["src", "data-src"] },
          missing_opt: { sel: ".missing", default: "N/A" },
          empty_fallback: { sel: ".missing-two", default: "default_val" },
          is_hd: { sel: ".hd", type: exists },
          views: { sel: ".views", cast: "int" },
          tags: { sel: ".tag", first: false, join: ", " }
        })
        | find_all(".maybe-missing", Value.Text) | set("maybe")
        | find(".subtitle") | set("subtitle")
        | find_all(".rank-label", Value.Text) | squish
            | map_values({"monthly rank": "ibox_rank_monthly", "weekly rank": "ibox_rank_weekly"})
            | set("mapped_ranks")
        | find_all("script", Value.Text) | strip_comments | squish
            | js_blocks(["VIDEO_SHOW", "flashvars_*"])
        | find_all("script", Value.Text) | filter(["ads_batch"]) | regex_extract("(https://[^\"']+)", 1) | first(1)
            | save("ad_url")
            | tee {
                query_params({clientType: "client_type", "channel[info]": "info_raw"})
              }
            | restore("ad_url")
            | query_param("channel[info]") | json_parse("info")
      }
      .select("a.thumb", "thumbs") {
        @["data-src", "src"] | set("img_url")
      }
      .coalesce_keys({
        final_title: ["VIDEO_SHOW.title", "title"],
        cover_out: ["cover", "missing_opt"]
      });
  )DSL";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("p1"));

  const std::string html = R"(
    <html><body>
      <h1>  Main   Title  </h1>
      <p class="subtitle">  Sub   Title </p>
      <img class="hero" data-src="https://cdn/hero.jpg" />
      <span class="views">42</span>
      <span class="hd"></span>
      <span class="tag">t1</span>
      <span class="tag">t2</span>
      <span class="rank-label">monthly rank</span>
      <span class="rank-label">weekly rank</span>
      <a class="thumb" src="https://cdn/a.jpg"></a>
      <script>
        var VIDEO_SHOW = {"title": "Show Title"};
        var flashvars_999 = {"id": 999};
        var u = "https://ads.test/_xa/ads_batch?clientType=mobile&channel[info]=%7B%22ok%22%3Atrue%7D";
      </script>
    </body></html>
  )";

  const auto out = scrapers["p1"].scrape_from_string(html);
  CHECK(out["final_title"].as<std::string>() == "Show Title");
  CHECK(out["cover_out"].as<std::string>() == "https://cdn/hero.jpg");
  CHECK_FALSE(out.contains("cover"));
  CHECK_FALSE(out.contains("missing_opt"));
  CHECK(out["empty_fallback"].as<std::string>() == "default_val");
  CHECK(out["is_hd"].as<bool>() == true);
  CHECK(out["views"].as<int>() == 42);
  CHECK(out["tags"].as<std::string>() == "t1, t2");
  CHECK(out["subtitle"].as<std::string>() == "Sub Title");
  CHECK_FALSE(out.contains("maybe"));
  REQUIRE(out["mapped_ranks"].is_array());
  CHECK(out["mapped_ranks"][0].as<std::string>() == "ibox_rank_monthly");
  CHECK(out["mapped_ranks"][1].as<std::string>() == "ibox_rank_weekly");
  CHECK(out["flashvars"]["id"].as<int>() == 999);
  CHECK(out["client_type"].as<std::string>() == "mobile");
  CHECK(out["info"]["ok"].as<bool>() == true);
  CHECK(out["thumbs"]["img_url"].as<std::string>() == "https://cdn/a.jpg");
}

TEST_CASE("Phase 2 DSL: pipe/use, include, each, when_exists/unless_exists/when_match, guards, finalize",
          "[dsl][phase2]") {
  const std::string dsl = R"DSL(
    pipe link_map = {
      text | squish -> "@key"
      | @href | squish -> "@value"
    };

    base_meta := Scraper()
      .select("html") {
        find("h1") -> "page_title"
        | abort_if_exists(".removed", "status", "removed")
      };

    catalog := Scraper()
      .include(base_meta)
      .select(".card", "items") {
        skip_if_exists(".ad")
        | find(".name") | skip_if_empty | set("name")
        | when_exists(".price") {
            find(".price") | when_match("\\$") { replace("$", "") } -> "price"
          }
        | unless_exists(".price") {
            default("free") -> "price"
          }
        | each(".links a", "links") { use(link_map) }
        | each(".variants .v", "variants") {
            find(".sku") -> "sku"
            | each(".opts span", "opts") { text | squish -> "label" }
          }
      }
      .select(".nonexistent-section") {
        text -> "never"
      }
      .finalize {
        coalesce_keys({heading: ["missing_heading", "page_title"]})
      };
  )DSL";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("catalog"));

  const std::string html = R"(
    <html><body>
      <h1>  Store Catalog  </h1>
      <div class="card ad"><span class="name">Buy Now Ad</span></div>
      <div class="card">
        <span class="name">Keyboard</span>
        <span class="price">$99</span>
        <div class="links"><a href="/docs">Docs</a><a href="/buy">Buy</a></div>
        <div class="variants">
          <div class="v"><span class="sku">K1</span><div class="opts"><span>Red</span><span>Blue</span></div></div>
        </div>
      </div>
      <div class="card">
        <span class="name">Manual</span>
      </div>
    </body></html>
  )";

  const auto out = scrapers["catalog"].scrape_from_string(html);
  // finalize ran even though final .nonexistent-section matched 0 nodes!
  CHECK(out["heading"].as<std::string>() == "Store Catalog");
  CHECK_FALSE(out.contains("page_title"));
  REQUIRE(out["items"].is_array());
  REQUIRE(out["items"].size() == 2);
  CHECK(out["items"][0]["name"].as<std::string>() == "Keyboard");
  CHECK(out["items"][0]["price"].as<std::string>() == "99");
  CHECK(out["items"][0]["links"]["Docs"].as<std::string>() == "/docs");
  CHECK(out["items"][0]["links"]["Buy"].as<std::string>() == "/buy");
  CHECK(out["items"][0]["variants"]["sku"].as<std::string>() == "K1");
  REQUIRE(out["items"][0]["variants"]["opts"].is_array());
  CHECK(out["items"][0]["variants"]["opts"].size() == 2);
  CHECK(out["items"][1]["name"].as<std::string>() == "Manual");
  CHECK(out["items"][1]["price"].as<std::string>() == "free");

  // abort_if_exists stops extraction early while preserving status & finalize
  const std::string removed_html = R"(
    <html><body>
      <h1>Gone</h1>
      <div class="removed"></div>
      <div class="card"><span class="name">Hidden</span></div>
    </body></html>
  )";
  const auto removed_out = scrapers["catalog"].scrape_from_string(removed_html);
  CHECK(removed_out["status"].as<std::string>() == "removed");
  CHECK_FALSE(removed_out.contains("items"));
  CHECK(removed_out["heading"].as<std::string>() == "Gone");
}

TEST_CASE("Phase 3 DSL: regex_find_all, regex_groups, compact numbers, parse_duration, relative dates, media/url helpers, index_json_ld",
          "[dsl][phase3]") {
  const std::string dsl = R"DSL(
    wild := Scraper()
      .select("html") {
        extract_meta(key="ld", include_json_ld=true, index_json_ld=true)
        | find(".views") | parse_number(compact=true, key="views")
        | find(".dur") | parse_duration(key="duration_sec")
        | find(".ago") | parse_date(output="date", now="2026-11-20T12:00:00Z") -> "posted_date"
        | find(".hero", attr="srcset") | parse_srcset("largest") -> "hero_img"
        | find(".bg", Value.Attribute, "style") | css_url -> "bg_img"
        | find(".sku") | regex_groups("(?P<cat>[a-z]+)-(?P<num>\\d+)", prefix="sku_")
        | find(".nums") | regex_find_all("\\d+") -> "all_nums"
        | find(".enc") | unescape_html -> "decoded"
        | find(".cf", Value.Attribute, "data-cfemail") | decode_cf_email -> "cf_email"
        | find("a.cf-link", Value.Attribute, "href") | cf_decode_email -> "cf_link_email"
        | find_all("a", Value.Attribute, "href")
            | filter_urls(allowed_domains=["example.com"], blocked_domains=["track.example.com"])
            | strip_query(drop_params=["utm_*", "fbclid"]) -> "clean_links"
      };
  )DSL";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("wild"));

  const std::string html = R"HTML(
    <html>
      <head>
        <script type="application/ld+json">{"@type": "Product", "name": "Widget"}</script>
      </head>
      <body>
        <span class="views">2.5M</span>
        <span class="dur">PT5M30S</span>
        <span class="ago">2 days ago</span>
        <img class="hero" srcset="/a.jpg 320w, /b.jpg 1080w" />
        <div class="bg" style="background: url('/bg.webp')"></div>
        <span class="sku">kbd-900</span>
        <span class="nums">x1 y22 z333</span>
        <span class="enc">A &amp; B</span>
        <span class="cf" data-cfemail="f1989f979eb19489909c819d94df929e9c">[email&#160;protected]</span>
        <a class="cf-link" href="/cdn-cgi/l/email-protection#f1989f979eb19489909c819d94df929e9c">Email</a>
        <a href="https://shop.example.com/item?id=5&utm_source=ad&fbclid=99">Keep</a>
        <a href="https://track.example.com/pixel?id=1">Blocked</a>
        <a href="https://other.net/out">External</a>
      </body>
    </html>
  )HTML";

  const auto out = scrapers["wild"].scrape_from_string(html);
  CHECK(out["ld"]["json_ld_by_type"]["Product"]["name"].as<std::string>() == "Widget");
  CHECK(out["views"].as<int64_t>() == 2500000);
  CHECK(out["duration_sec"].as<int64_t>() == 330);
  CHECK(out["posted_date"].as<std::string>() == "2026-11-18");
  CHECK(out["hero_img"].as<std::string>() == "/b.jpg");
  CHECK(out["bg_img"].as<std::string>() == "/bg.webp");
  CHECK(out["sku_cat"].as<std::string>() == "kbd");
  CHECK(out["sku_num"].as<std::string>() == "900");
  REQUIRE(out["all_nums"].is_array());
  CHECK(out["all_nums"].size() == 3);
  CHECK(out["decoded"].as<std::string>() == "A & B");
  CHECK(out["cf_email"].as<std::string>() == "info@example.com");
  CHECK(out["cf_link_email"].as<std::string>() == "info@example.com");
  CHECK(out["clean_links"].as<std::string>() == "https://shop.example.com/item?id=5");
}

TEST_CASE("Cleanup seams: lexical nested select, 0-match top-level transforms, strict sinks, regex default, and replace default",
          "[dsl][seams]") {
  const std::string dsl = R"DSL(
    nested_scoping := Scraper()
      | $(".card", "cards") {
          find(".title") -> "title"
          | select(".tag", "tags") { text | squish -> "name" }
          | $(".meta") {
              @id -> "meta_id"
              | flatten()
            }
          | rename_keys({"title": "heading"})
        }
      | $(".nonexistent") { text -> "missing" }
      | jmespath("{cards: cards, checked: `true`}");

    sink_and_defaults := Scraper()
      | $("div") {
          find(".text") | replace("a", "b") -> "replaced_all"
          | find(".text") | replace("a", "b", first_only=true) -> "replaced_first"
          | find(".code") | regex_replace("abc", "X") -> "case_sens"
          | find(".code") | regex_replace("abc", "X", flags="i") -> "case_insens"
          | find(".code") | regex_replace("abc", "X", flags="multiline") -> "multiline_case_sens"
          | find_all(".item") | count("n") -> "after_count_empty"
          | find(".sku") | regex_groups("(?P<p>[a-z]+)-(?P<n>\\d+)") -> "after_rg_empty"
        };
  )DSL";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);

  const std::string html1 = R"HTML(
    <span class="tag">OUTSIDE</span>
    <div class="card">
      <h2 class="title">Card 1</h2>
      <span class="tag">c1_t1</span>
      <span class="tag">c1_t2</span>
      <div class="meta" id="m1"></div>
    </div>
    <div class="card">
      <h2 class="title">Card 2</h2>
      <span class="tag">c2_t1</span>
    </div>
  )HTML";
  const auto out1 = scrapers["nested_scoping"].scrape_from_string(html1);
  CHECK(out1["checked"].as<bool>() == true);
  REQUIRE(out1["cards"].is_array());
  REQUIRE(out1["cards"].size() == 2);
  CHECK(out1["cards"][0]["heading"].as<std::string>() == "Card 1");
  REQUIRE(out1["cards"][0]["tags"].size() == 2);
  CHECK(out1["cards"][0]["tags"][0]["name"].as<std::string>() == "c1_t1");
  CHECK(out1["cards"][0]["meta_id"].as<std::string>() == "m1");
  CHECK(out1["cards"][1]["heading"].as<std::string>() == "Card 2");
  CHECK(out1["cards"][1]["tags"]["name"].as<std::string>() == "c2_t1");

  const std::string html2 = R"HTML(
    <div>
      <span class="text">a-a-a</span>
      <span class="code">ABC abc</span>
      <span class="item">one</span>
      <span class="item">two</span>
      <span class="sku">kbd-99</span>
    </div>
  )HTML";
  const auto out2 = scrapers["sink_and_defaults"].scrape_from_string(html2);
  CHECK(out2["replaced_all"].as<std::string>() == "b-b-b");
  CHECK(out2["replaced_first"].as<std::string>() == "b-a-a");
  CHECK(out2["case_sens"].as<std::string>() == "ABC X");
  CHECK(out2["case_insens"].as<std::string>() == "X X");
  CHECK(out2["multiline_case_sens"].as<std::string>() == "ABC X");
  CHECK(out2["n"].as<int64_t>() == 2);
  CHECK_FALSE(out2.contains("after_count_empty"));
  CHECK(out2["p"].as<std::string>() == "kbd");
  CHECK(out2["n_0"].as<std::string>() == "99");
  CHECK_FALSE(out2.contains("after_rg_empty"));

  // Nested select without block inside { ... } is rejected
  CHECK_THROWS_AS(
      parser.parse(R"(s = Scraper() | $("div") { $("span") | text -> "x" };)"),
      std::runtime_error);

  // Multiline strings in DSL (double and single quoted) with JMESPath
  const std::string dsl_multiline = R"(
    multiline_test = Scraper()
      .$("div") {
        find(".title") | clean -> "title"
        | find(".author") | clean -> "author"
      }
      | jmespath("{
          title: title,
          author: author
        }")
  )";
  auto scrapers_ml = parser.parse(dsl_multiline);
  const std::string html_ml = R"(
    <div>
      <span class="title">Test Title</span>
      <span class="author">Alice</span>
    </div>
  )";
  const auto out_ml = scrapers_ml["multiline_test"].scrape_from_string(html_ml);
  CHECK(out_ml["title"].as<std::string>() == "Test Title");
  CHECK(out_ml["author"].as<std::string>() == "Alice");
}

TEST_CASE("DSL deobfuscation and hydration steps") {
  const std::string dsl_src = R"(
    deobfuscate = Scraper()
      .$("span.rot") { text | rot13 -> "rot" }
      .$("span.rev") { text | reverse_text -> "rev" }
      .$("div.vis") { visible_text -> "vis" }
      .$("script#__NUXT_DATA__") { text | parse_devalue("nuxt") }
      .$("script.rsc") { text | parse_rsc("rsc") }
      .$("pre.m3u8") { text | parse_m3u8("hls") }
  )";
  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl_src);
  const std::string html = R"(
    <html><body>
      <span class="rot">uryyb</span>
      <span class="rev">dlrow</span>
      <div class="vis">ok<span style="display:none">bad</span></div>
      <script id="__NUXT_DATA__">[{"ok":1}, true]</script>
      <script class="rsc">self.__next_f.push([1, "0:{\"ready\":true}\n"])</script>
      <pre class="m3u8">#EXTM3U
#EXTINF:5.0,
a.ts</pre>
    </body></html>
  )";
  const auto out = scrapers["deobfuscate"].scrape_from_string(html);
  CHECK(out["rot"].as<std::string>() == "hello");
  CHECK(out["rev"].as<std::string>() == "world");
  CHECK(out["vis"].as<std::string>() == "ok");
  CHECK(out["nuxt"]["ok"].as<bool>() == true);
  CHECK(out["rsc"]["ready"].as<bool>() == true);
  CHECK(out["hls"]["segments"][0]["uri"].as<std::string>() == "a.ts");
}

TEST_CASE("DSL metadata standards steps and format_metadata post-processor",
          "[dsl][metadata][dsl_metadata]") {
  const std::string dsl_src = R"(
    meta_all = Scraper()
      | $("html") {
          extract_meta(key="meta", format="spec", resolve_urls=true, base_url="https://example.com/")
          | microdata(key="microdata", resolve_urls=true, base_url="https://example.com/", format="spec")
          | extract_links(key="links", base_url="https://example.com/", format="spec")
          | rdfa(key="rdfa", resolve_urls=true, base_url="https://example.com/", format="common")
          | microformats(key="mf2", base_url="https://example.com/", format="spec")
          | coins(key="coins", format="common")
        }
      | format_metadata(profile="citation", source_key="meta", target_key="citation")
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl_src);
  const std::string html = R"(
    <html lang="en">
      <head>
        <title>DSL Meta</title>
        <meta property="og:title" content="OG DSL">
        <meta property="og:image" content="/img.png">
        <meta name="citation_title" content="Paper Title">
        <meta name="citation_doi" content="10.1000/dsl">
        <link rel="alternate" type="application/rss+xml" href="/rss.xml">
      </head>
      <body vocab="https://schema.org/">
        <div itemscope itemtype="https://schema.org/Thing"><span itemprop="name">MD</span></div>
        <div typeof="Person"><span property="name">Ada</span></div>
        <article class="h-entry"><h1 class="p-name">MF2</h1></article>
        <span class="Z3988" title="ctx_ver=Z39.88-2004&amp;rft_val_fmt=info%3Aofi%2Ffmt%3Akev%3Amtx%3Ajournal&amp;rft.atitle=COinS+Title"></span>
      </body>
    </html>
  )";

  const auto out = scrapers["meta_all"].scrape_from_string(html);
  CHECK(out["meta"]["open_graph"]["images"][0]["url"].as<std::string>() ==
        "https://example.com/img.png");
  CHECK(out["microdata"]["items"][0]["properties"]["name"][0].as<std::string>() ==
        "MD");
  CHECK(out["links"]["discovery"]["feeds"][0]["href"].as<std::string>() ==
        "https://example.com/rss.xml");
  CHECK(out["rdfa"][0]["name"].as<std::string>() == "Ada");
  CHECK(out["mf2"]["items"][0]["properties"]["name"][0].as<std::string>() ==
        "MF2");
  CHECK(out["coins"][0]["title"].as<std::string>() == "COinS Title");
  CHECK(out["citation"]["title"].as<std::string>() == "Paper Title");
  CHECK(out["citation"]["doi"].as<std::string>() == "10.1000/dsl");
}

TEST_CASE("Lexer tokenizes literals, tracks positions, and reports bad input",
          "[dsl][lexer][edge]") {
  using scraper::dsl::Lexer;
  using scraper::dsl::Token;
  Lexer lx("let x = 12;\n# comment\n// other\n  y := 1.5e3 -> \"s\\\"q\" /* c */ true null");
  const Token::Type expected[] = {
      Token::Type::LET,   Token::Type::IDENTIFIER, Token::Type::ASSIGN,
      Token::Type::NUMBER, Token::Type::SEMICOLON, Token::Type::IDENTIFIER,
      Token::Type::COLON_ASSIGN, Token::Type::FLOAT, Token::Type::ARROW,
      Token::Type::STRING, Token::Type::BOOL, Token::Type::NULL_LIT,
      Token::Type::END_OF_FILE};
  for (const auto want : expected) {
    const Token t = lx.next_token();
    REQUIRE(t.type == want);
    if (want == Token::Type::NUMBER) CHECK(t.value == "12");
    if (want == Token::Type::FLOAT) CHECK(t.value == "1.5e3");
    if (want == Token::Type::STRING) CHECK(t.value == "s\"q");
    if (want == Token::Type::IDENTIFIER && t.value == "y") {
      CHECK(t.line == 4);
      CHECK(t.column == 3);
    }
  }
  // EOF is sticky
  CHECK(lx.next_token().type == Token::Type::END_OF_FILE);

  Lexer unterminated("\"abc");
  CHECK_THROWS_AS((void)unterminated.next_token(), std::runtime_error);
  Lexer bad_char("`");
  CHECK_THROWS_AS((void)bad_char.next_token(), std::runtime_error);
  Lexer comment_only("/* never closed");
  CHECK_NOTHROW((void)comment_only.next_token());
  Lexer empty("");
  CHECK(empty.next_token().type == Token::Type::END_OF_FILE);
}

TEST_CASE("DslParser handles empty sources and structural errors",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;
  CHECK(parser.parse("").empty());
  CHECK(parser.parse("# only a comment\n// and another\n").empty());

  const char *bad_sources[] = {
      R"(s = Scraper(;)",                                  // unbalanced paren
      R"(s = Scraper().select("a";)",                      // unbalanced call
      R"(let = 5;)",                                       // let w/o name
      R"(let x;)",                                         // let w/o value
      R"(= Scraper();)",                                   // no name
      R"(s = Scraper().;)",                                // dangling dot
      R"(s = Scraper().select([1, 2);)",                   // unbalanced list
      R"(s = Scraper() | $("h1") { text | trim( };)",      // unbalanced in block
      R"(s = Scraper() | $("h1") { text )",                // unclosed block
  };
  for (const char *src : bad_sources) {
    INFO("source: " << src);
    CHECK_THROWS_AS(parser.parse(src), std::runtime_error);
  }
}

TEST_CASE("DslParser rejects incomplete statements and trailing junk",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;
  CHECK_NOTHROW(parser.parse(R"(s = Scraper())"));
  for (const char *bad : {R"(s = ;)",
                          R"(s = Scraper().select("a", "b") extra;)"}) {
    INFO("source: " << bad);
    CHECK_THROWS_AS(parser.parse(bad), std::runtime_error);
  }
}

TEST_CASE("DslParser parse_file reads files and rejects directories and corrupt content",
          "[dsl][edge]") {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "xsel_dsl_parse_file_test";
  fs::create_directories(dir);
  const fs::path good = dir / "good.dsl";
  const fs::path bad = dir / "bad.dsl";
  const fs::path empty = dir / "empty.dsl";
  { std::ofstream(good) << R"(t := Scraper().select("h1").text().set("title");)"; }
  { std::ofstream(bad, std::ios::binary) << std::string("s = \xFF\xFE\x00 Scraper();", 17); }
  { std::ofstream touch(empty); }

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse_file(good.string());
  REQUIRE(scrapers.contains("t"));
  const auto out = scrapers["t"].scrape_from_string("<h1>Hi</h1>");
  CHECK(out["title"].as<std::string>() == "Hi");

  CHECK(parser.parse_file(empty.string()).empty());
  CHECK_THROWS_AS(parser.parse_file(bad.string()), std::runtime_error);
  CHECK_THROWS_AS(parser.parse_file(dir.string()), std::runtime_error);

  std::error_code ec;
  fs::remove_all(dir, ec);
}

TEST_CASE("DSL step registry rejects bad arities, types, and unknown enums",
          "[dsl][registry][edge]") {
  scraper::dsl::DslParser parser;
  const char *bad_sources[] = {
      R"(s = Scraper().select();)",
      R"(s = Scraper().select(1, 2, 3, 4, 5, 6, 7, 8);)",
      R"(s = Scraper().find(".a", Value.Bogus);)",
      R"(s = Scraper().find(".a", "nope");)",
      R"(s = Scraper().first("x");)",
      R"(s = Scraper().first(-1);)",
      R"(s = Scraper().set();)",
      R"(s = Scraper().set(1);)",
      R"(s = Scraper().merge_keys("a", "b");)",
      R"(s = Scraper().regex_replace("a");)",
      R"(s = Scraper().rename_keys(["a", "b", "c"]);)",
      R"(s = Scraper().unknown_step();)",
  };
  for (const char *src : bad_sources) {
    INFO("source: " << src);
    CHECK_THROWS_AS(parser.parse(src), std::runtime_error);
  }
}

TEST_CASE("DslParser rejects undefined variables and keeps variables per parser",
          "[dsl][edge]") {
  scraper::dsl::DslParser defined;
  auto first = defined.parse(R"(let a = "h1"; s := Scraper().select(a).text().set("t");)");
  REQUIRE(first.contains("s"));
  const auto ok = first.at("s").scrape_from_string("<h1>x</h1>");
  REQUIRE(ok.contains("t"));
  CHECK(ok["t"].as<std::string>() == "x");

  // A fresh parser has no variable `a`; using `a` must throw instead of silently matching nothing.
  scraper::dsl::DslParser fresh;
  CHECK_THROWS_AS(fresh.parse(R"(s := Scraper().select(a).text().set("t");)"),
                  std::runtime_error);
}
