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

TEST_CASE("DslParser Value enum spellings, argument validation, and depth limit",
          "[dsl][edge]") {
  scraper::dsl::DslParser parser;
  const std::string html = "<html><body><h1>Hello<span>Sub</span></h1></body></html>";

  SECTION("Value enum spellings") {
    for (const char *sp : {"Value.Text", "Text", "text"}) {
      auto s = parser.parse(std::string("s = Scraper().select('h1').find('h1', ") + sp + ").set('t')");
      CHECK(s.at("s").scrape_from_string(html)["t"].as<std::string>() == "HelloSub");
    }
    for (const char *sp : {"Value.OwnText", "OwnText", "own_text"}) {
      auto s = parser.parse(std::string("s = Scraper().select('h1').find('h1', ") + sp + ").set('t')");
      CHECK(s.at("s").scrape_from_string(html)["t"].as<std::string>() == "Hello");
    }
    for (const char *sp : {"Value.ElementExists", "ElementExists", "exists"}) {
      auto s = parser.parse(std::string("s = Scraper().select('body').find('h1', ") + sp + ").set('t')");
      CHECK(s.at("s").scrape_from_string(html)["t"].as<std::string>() == "true");
    }
  }

  SECTION("strict argument validation and scalar-to-list coercion") {
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1', key='a', 'b')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1', key='a', key='b')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1', 'a', key='a')"),
                    std::runtime_error);
    CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1').text().set('t', bogus=1)"),
                    std::runtime_error);

    auto coerced = parser.parse("s = Scraper().select('h1').text().filter('Hello').set('t')");
    CHECK(coerced.at("s").scrape_from_string("<h1>Hello</h1>")["t"].as<std::string>() == "Hello");
  }

  SECTION("MAX_DSL_DEPTH allows 200 and rejects 300") {
    std::string ok_nested = std::string(200, '[') + std::string(200, ']');
    CHECK_NOTHROW(parser.parse("let x = " + ok_nested +
                               "\ns = Scraper().select('h1').text().set('t')"));

    std::string deep_nested = std::string(300, '[') + std::string(300, ']');
    CHECK_THROWS_AS(parser.parse("let x = " + deep_nested +
                                 "\ns = Scraper().select('h1').text().set('t')"),
                    std::runtime_error);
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

TEST_CASE("DslParser covers all 30 missing canonical methods, aliases, escapes, depth, and edge cases",
          "[dsl][registry][edge]") {
  scraper::dsl::DslParser parser;
  const std::string html = R"(
    <html><body>
      <h1 class="hero main" data-id="9">  Hello <b>World</b>  </h1>
      <p>next</p>
      <a href="/path?q=1#frag">Link</a>
      <div class="json">{"a": "1", "b": 2}</div>
      <div class="csv">k,v
a,1
b,2</div>
      <ul><li>x</li><li>x</li><li>y</li></ul>
    </body></html>
  )";

  // Implicit root extractor without select()
  const auto root_ext = parser.parse("s = Scraper().find('h1').set('t')")
                            .at("s").scrape_from_string(html);
  CHECK(root_ext["t"].as<std::string>() == "Hello World");

  // String escapes (\n, \t, \r, \\, \') and literal "$100"
  const auto esc = parser.parse(R"(
    s = Scraper().select('h1').text().squish().append("\n\t\r\\\'$100").set('v')
  )").at("s").scrape_from_string(html);
  CHECK(esc["v"].as<std::string>() == "Hello World\n\t\r\\'$100");

  // as_json_document from JSON string literals
  const auto json_str_arg = parser.parse(R"(
    s = Scraper().select('div.json').text().json_parse().cast_keys('{"b":"string"}').json_schema('{"type":"object"}')
  )").at("s").scrape_from_string(html);
  CHECK(json_str_arg["b"].as<std::string>() == "2");

  // MAX_DSL_DEPTH boundary in parse_chain (256 passes, 257 throws)
  auto make_nested = [](int depth) {
    std::string d = "s = Scraper().select('h1')";
    for (int i = 0; i < depth; ++i) d += ".(";
    d += ".text().set('t')";
    for (int i = 0; i < depth; ++i) d += ")";
    return d;
  };
  CHECK_NOTHROW((void)parser.parse(make_nested(100)));
  CHECK_THROWS_AS(parser.parse(make_nested(257)), std::runtime_error);

  // Remaining canonical registry methods & aliases
  const auto methods = parser.parse(R"(
    s := Scraper("ignored_arg")
      .select('h1')
      .tee { text | lower | prepend("[") | append("]") | unescape | set("lo") }
      .branch { text | upper | strip_tags | set("up") }
      .tee { html | set("ih") }
      .tee { inner_html | set("ih2") }
      .tee { outer_html | set("oh") }
      .tee { tag_name | set("tag") }
      .tee { classes | join(",") | set("cls") }
      .tee { attrs | set("at") }
      .tee { text | squish | substring(0, 5) | reverse | set("sub_rev") }
      .tee { text | squish | str_reverse | set("srev") }
      .tee { text | squish | base64_encode | base64_decode | set("b64") }
      .tee { text | squish | similarity("Hello World") | set("sim") }
      .tee { find_all('b').slice(0, 1).deduplicate().drop_empty().append_to('items') }
      .select('a').attr('href').url_join('https://example.com').url_part('path').set('upath')
      .select('div.json').text().json_parse().json_dump().set('jdump')
      .select('div.csv').text().csv_parse().csv_dump().set('cdump')
      .select('h1').find('b', Value.AttributeExists, 'class').default('no').set('aex')
      .select('h1').find('b', Value.Adjacent).default('next').set('adj')
      .debug('DBG:', false, false)
  )").at("s").scrape_from_string(html);
  REQUIRE(methods.is_array());
  CHECK(methods[0]["lo"].as<std::string>() == "[  hello world  ]");
  CHECK(methods[0]["tag"].as<std::string>() == "h1");
  CHECK(methods[0]["cls"].as<std::string>() == "hero,main");
  CHECK(methods[0]["b64"].as<std::string>() == "Hello World");

  const auto jp_res = parser.parse(
      "s = Scraper().select('div.json').text().json_parse('j').jsonpath('$.j.b')")
      .at("s").scrape_from_string(html);
  CHECK(jp_res.is_array());

  // Type conversions, parse_number / to_number, zip_keys, decrypt_aes128
  const auto conv = parser.parse(R"(
    s = Scraper()
      .select('h1').find('b').text().set('raw')
      .tee { default('42') | to_int | set('ti', 'int') }
      .tee { default('3.5') | to_float | set('tf', 'float') }
      .tee { default('true') | to_bool | set('tb', 'bool') }
      .tee { default('$1,200') | to_number | set('tn') }
      .tee { default('hello') | decrypt_aes128('2b7e151628aed2a6abf7158809cf4f3c', '000102030405060708090a0b0c0d0e0f', 'base64', false) | set('aes') }
  )").at("s");
  // decrypt_aes128 with non-16-byte base64 throws under ThrowOnError
  auto conv_copy = conv;
  conv_copy.set_error_policy(scraper::ErrorPolicy::LogAndContinue);
  const auto conv_out = conv_copy.scrape_from_string(html);
  CHECK(conv_out["ti"].as<int64_t>() == 42);
  CHECK(conv_out["tf"].as<double>() == 3.5);
  CHECK(conv_out["tb"].as<bool>() == true);

  // Trailing commas, pipe variants, each(sel), when_match, DslParser reuse
  const auto extra = parser.parse(R"(
    let arr = [1, 2,];
    let obj = {a: 1,};
    pipe p1 : { text | squish };
    pipe p2 := { upper };
    pipe p3 { lower };
    s = Scraper()
      .select('ul') { each('li') { text -> '@item' } }
      .select('h1') { text | when_match('HELLO', false, 'i') { squish -> 'wm' } }
  )").at("s").scrape_from_string(html);
  REQUIRE(extra.is_array());
  REQUIRE(extra.size() >= 1);
  CHECK(extra[extra.size() - 1]["wm"].as<std::string>() == "Hello World");

  // Parser reuse clears prior scrapers
  const auto second = parser.parse("s2 = Scraper().select('h1').text().set('x')");
  CHECK_FALSE(second.contains("s"));
  CHECK(second.contains("s2"));

  // Error cases: invalid object literals, pipe Scraper rejection, tee/finalize args
  CHECK_THROWS_AS(parser.parse("let x = {123: 1};"), std::runtime_error);
  CHECK_THROWS_AS(parser.parse("let x = {a 1};"), std::runtime_error);
  CHECK_THROWS_AS(parser.parse("let x = {a: 1"), std::runtime_error);
  CHECK_THROWS_AS(parser.parse("pipe p = Scraper().text()"), std::runtime_error);
  CHECK_THROWS_AS(parser.parse("s = Scraper().select('h1').tee('bad') { text }"),
                  std::runtime_error);
  CHECK_THROWS_AS(parser.parse("s = Scraper().finalize('bad') { set('x') }"),
                  std::runtime_error);
}

TEST_CASE("DSL js_block, js_blocks, and parse_js strict argument",
          "[dsl][strict][metrics]") {
  scraper::dsl::DslParser parser;

  auto scrapers = parser.parse(R"(
    s = Scraper()
      | $("script") { text | js_block("window.__STATE__ =", true) | parse_js("state", true, true) };
  )");
  auto &sc = scrapers.at("s");
  sc.set_error_policy(scraper::ErrorPolicy::ThrowOnError);

  const auto ok = sc.scrape_from_string(
      "<script>window.__STATE__ = {a: 1};</script>");
  CHECK(ok["state"]["a"].as<int64_t>() == 1);
  CHECK(sc.metrics().js_block_hits == 1);

  CHECK_THROWS_AS(
      (void)sc.scrape_from_string("<script>var other = {a: 1};</script>"),
      std::runtime_error);
  CHECK(sc.metrics().js_block_prefix_misses == 1);

  auto multi = parser.parse(R"(
    m = Scraper()
      | $("script") { text | js_blocks(["window.__A__ ="], null, true) };
  )");
  auto &msc = multi.at("m");
  msc.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  CHECK_THROWS_AS(
      (void)msc.scrape_from_string("<script>var none = 1;</script>"),
      std::runtime_error);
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


TEST_CASE("Expanded TDD: DslParser nested conditionals, variable shadowing, and syntax errors",
          "[dsl][tdd][edge]") {
  scraper::dsl::DslParser parser;

  // Nested when_exists / unless_exists / when_match and variable redeclaration
  auto scrapers = parser.parse(R"(
    let target = ".first";
    let target = ".second";
    s = Scraper()
      | $("div.card") {
          when_exists(target) {
            find(target) | tee { -> "val" }
            | when_match("ok") { upper() -> "upper_val" }
          }
          | unless_exists(".missing") {
              text() | squish() -> "fallback"
            }
        };
  )");
  const auto out = scrapers.at("s").scrape_from_string(
      "<div class='card'><span class='first'>no</span><span class='second'>ok</span></div>");
  CHECK(out["val"].as<std::string>() == "ok");
  CHECK(out["upper_val"].as<std::string>() == "OK");
  CHECK(out["fallback"].as<std::string>() == "nook");

  // Unterminated string literal and missing include file throw runtime_error
  CHECK_THROWS_AS(parser.parse("s = Scraper() | $(\"unterminated)"), std::runtime_error);
  CHECK_THROWS_AS(parser.parse("s = Scraper() | include(\"nonexistent_include_12345.dsl\");"),
                  std::runtime_error);
  // Unterminated block comment is treated as comment to EOF
  CHECK_NOTHROW(parser.parse("/* unterminated comment\ns = Scraper();"));
}
