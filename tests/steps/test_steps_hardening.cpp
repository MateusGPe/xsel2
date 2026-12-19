#include "scraper/scraper.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>

TEST_CASE("Steps hardening: Microdata nested items in spec and common formats",
          "[steps][extraction][hardening]") {
  // Arrange
  const std::string html = R"(
    <html><body>
      <div itemscope itemtype="https://schema.org/Product">
        <span itemprop="name">Widget</span>
        <div itemprop="offers" itemscope itemtype="https://schema.org/Offer">
          <span itemprop="price">19.99</span>
        </div>
      </div>
    </body></html>
  )";

  // Act
  scraper::ScraperBuilder sb_spec;
  sb_spec.Select("body").Microdata("md", false, "", {}, "spec");
  const auto out_spec = sb_spec.scrape_from_string(html);

  scraper::ScraperBuilder sb_common;
  sb_common.Select("body").Microdata("md", false, "", {}, "common");
  const auto out_common = sb_common.scrape_from_string(html);

  // Assert
  REQUIRE(out_spec["md"].is_object());
  REQUIRE(out_spec["md"]["items"].is_array());
  REQUIRE(out_spec["md"]["items"].size() == 1);
  CHECK(out_spec["md"]["items"][0]["properties"]["name"][0].as<std::string>() ==
        "Widget");
  CHECK(out_spec["md"]["items"][0]["properties"]["offers"][0]["properties"]
                ["price"][0]
                    .as<std::string>() == "19.99");

  REQUIRE(out_common["md"].is_object());
  REQUIRE(out_common["md"]["items"].is_array());
  REQUIRE(out_common["md"]["items"].size() == 1);
  CHECK(out_common["md"]["items"][0]["name"].as<std::string>() == "Widget");
  CHECK(out_common["md"]["items"][0]["offers"]["price"].as<std::string>() ==
        "19.99");
}

TEST_CASE("Steps hardening: TableStep colspan and empty cells",
          "[steps][dom][hardening]") {
  // Arrange
  const std::string html = R"(
    <table>
      <thead><tr><th>A</th><th>B</th></tr></thead>
      <tbody><tr><td colspan="2">Merged</td></tr></tbody>
    </table>
  )";

  // Act
  scraper::ScraperBuilder sb;
  sb.Select("table").Table("tbl");
  const auto out = sb.scrape_from_string(html);

  // Assert
  REQUIRE(out["tbl"].is_array());
  REQUIRE(out["tbl"].size() == 1);
  CHECK(out["tbl"][0]["A"].as<std::string>() == "Merged");
}

TEST_CASE("Steps hardening: SliceSelectionStep and type step boundaries",
          "[steps][type][hardening]") {
  // Arrange
  const std::string html = "<ul><li>10</li><li>20</li><li>30</li></ul>";

  // Act
  scraper::ScraperBuilder sb;
  sb.Select("ul").FindAll("li").Slice(1, 10).ParseNumber(".", ",", false,
                                                         "nums");
  const auto out = sb.scrape_from_string(html);

  // Assert
  REQUIRE(out["nums"].is_array());
  REQUIRE(out["nums"].size() == 2);
  CHECK(out["nums"][0].as<int>() == 20);
  CHECK(out["nums"][1].as<int>() == 30);

  // Arrange & Act: ParsePrice & ParseBytes on invalid/empty strings
  const std::string price_html = "<div><p>$1,234.50</p><p>not-a-price</p></div>";
  scraper::ScraperBuilder sb_price;
  sb_price.Select("div").FindAll("p").ParsePrice("prices");
  const auto out_price = sb_price.scrape_from_string(price_html);

  REQUIRE(out_price["prices"].is_object());
  CHECK(out_price["prices"]["amount"].as<double>() == Catch::Approx(1234.5));
  CHECK(out_price["prices"]["currency"].as<std::string>() == "USD");

  const std::string bytes_html = "<div><p>1.5 GiB</p><p>bad</p></div>";
  scraper::ScraperBuilder sb_bytes;
  sb_bytes.Select("div").FindAll("p").ParseBytes("bytes", "bytes");
  const auto out_bytes = sb_bytes.scrape_from_string(bytes_html);

  REQUIRE(out_bytes["bytes"].is_number());
  CHECK(out_bytes["bytes"].as<uint64_t>() == 1610612736ULL);
}

TEST_CASE("Steps hardening: ClosestStep and SiblingsStep validate selectors and propagate error policy",
          "[steps][control_flow][hardening]") {
  // Invalid or empty selectors must fail fast at construction
  CHECK_THROWS(scraper::ClosestStep(""));
  CHECK_THROWS(scraper::ClosestStep("[[[invalid"));
  CHECK_THROWS(scraper::SiblingsStep("[[[invalid"));

  // Sub-extractor error policy must propagate through Each / Closest / Parent / Siblings
  const std::string html = "<div><p class='a'><span>ok</span></p></div>";
  scraper::ScraperBuilder sb_each;
  sb_each.set_error_policy(scraper::ErrorPolicy::ThrowOnError);
  sb_each.Select("div").Each("p", "", {
      std::make_shared<scraper::QueryAllStep>("missing", scraper::QueryAllStep::Type::Text,
                                              std::vector<std::string>{}, true, true),
      std::make_shared<scraper::SetStep>("x"),
  });
  CHECK_THROWS(sb_each.scrape_from_string(html));

  scraper::ScraperBuilder sb_collect;
  sb_collect.set_error_policy(scraper::ErrorPolicy::CollectErrors);
  auto sub_ext = std::make_shared<scraper::Extractor>();
  sub_ext->append_step(std::make_shared<scraper::QueryAllStep>(
      "missing", scraper::QueryAllStep::Type::Text, std::vector<std::string>{}, true, true));
  sub_ext->append_step(std::make_shared<scraper::SetStep>("x"));
  sb_collect.Select("span").Closest("p", "", false, false, false, sub_ext);
  (void)sb_collect.scrape_from_string(html);
  CHECK(sb_collect.errors().size() == 1);
}

TEST_CASE("Steps hardening: RegexCountStep nested key, Lists/Headings clear, ExtractMeta/FormatMetadata validation",
          "[steps][hardening]") {
  // RegexCountStep respects nested dot-path keys via insert_into_json
  scraper::ScraperBuilder sb_rc;
  sb_rc.Select("p").Text().RegexCount("[0-9]+", std::nullopt, "stats.digits");
  const auto rc_out = sb_rc.scrape_from_string("<p>a1 b22 c333</p>");
  REQUIRE(rc_out.contains("stats"));
  REQUIRE(rc_out["stats"].is_object());
  CHECK(rc_out["stats"]["digits"].as<int64_t>() == 3);

  // ListsStep and HeadingsStep clear stale values when node is invalid and key is non-empty
  scraper::ScraperBuilder sb_clear;
  sb_clear.Select("div").Text().Lists("lists");
  const auto clr_out = sb_clear.scrape_from_string("<div>hello</div>");
  CHECK_FALSE(clr_out.contains("lists"));

  // ExtractMetaStep and FormatMetadataStep reject unknown format / profile
  CHECK_THROWS_AS(scraper::ExtractMetaStep("meta", true, {}, false, "bogus_format"),
                  std::invalid_argument);
  CHECK_THROWS_AS(scraper::FormatMetadataStep("meta", "", "bogus_profile"), std::invalid_argument);

  // JsonPointerStep & GroupByStep increment dict_key_misses on missing target/key
  scraper::ScraperBuilder sb_miss;
  sb_miss.JsonPointer("/missing", "out");
  (void)sb_miss.scrape_from_string("<div></div>");
  CHECK(sb_miss.metrics().dict_key_misses >= 1);

  scraper::ScraperBuilder sb_gb;
  sb_gb.Select("p").Text().Set("items").GroupBy("items", "missing_key", "grouped");
  (void)sb_gb.scrape_from_string("<p>a</p>");
  CHECK(sb_gb.metrics().dict_key_misses >= 1);
}

TEST_CASE("price_bytes_steps and FormatDateStep edge branches",
          "[steps][price][bytes][branch]") {
  // FormatDateStep rejects unknown timezone
  CHECK_THROWS_AS(
      scraper::FormatDateStep("%Y-%m-%d", "Mars/Olympus_Mons", "", "d"),
      std::invalid_argument);
  // ParseBytesStep rejects unknown output unit
  CHECK_THROWS_AS(scraper::ParseBytesStep("parsec", "sz"),
                  std::invalid_argument);

  // ParsePriceStep: prefix mode, key mode, and inline values mode + ISO/symbol/EU/US/negative/invalid
  {
    scraper::ScraperBuilder sb;
    sb.Select("body")
        .FindAll("span.p")
        .ParsePrice("", "p_", "USD")
        .Select("body")
        .FindAll("span.k")
        .ParsePrice("items", "", "EUR");
    const auto out = sb.scrape_from_string(
        R"(<span class="p">EUR 1.234,56</span><span class="p">-12.50</span><span class="p">free</span>)"
        R"(<span class="k">R$ 0,500</span><span class="k">1,234.56</span><span class="k">¥ 500</span>)");
    REQUIRE(out["p_amount"].is_array());
    CHECK(out["p_amount"][0].as<double>() == Catch::Approx(1234.56));
    CHECK(out["p_currency"][0].as<std::string>() == "EUR");
    CHECK(out["p_amount"][1].as<double>() == Catch::Approx(-12.5));
    CHECK(out["p_currency"][1].as<std::string>() == "USD");

    REQUIRE(out["items"].is_array());
    REQUIRE(out["items"].size() == 3);
    CHECK(out["items"][0]["currency"].as<std::string>() == "BRL");
    CHECK(out["items"][0]["amount"].as<double>() == Catch::Approx(0.5));
    CHECK(out["items"][1]["amount"].as<double>() == Catch::Approx(1234.56));
    CHECK(out["items"][2]["currency"].as<std::string>() == "JPY");
  }

  // ParsePriceStep inline values mode (no key, no prefix)
  {
    scraper::ScraperBuilder sb;
    sb.Select("span").Text().ParsePrice("", "", "USD").Set("raw_json");
    const auto out = sb.scrape_from_string("<span>£ 19.99</span>");
    CHECK(out["raw_json"].as<std::string>().find("GBP") != std::string::npos);
  }

  // ParseBytesStep: bytes (int64), KiB (double), invalid/empty/negative/plus skipped or parsed
  {
    scraper::ScraperBuilder sb;
    sb.Select("ul")
        .FindAll("li")
        .ParseBytes("B", "b")
        .Select("ul")
        .FindAll("li")
        .ParseBytes("KiB", "kib");
    const auto out = sb.scrape_from_string(
        "<ul><li></li><li>bad</li><li>10 KB</li><li>+2 KiB</li><li>512 B</li></ul>");
    REQUIRE(out["b"].is_array());
    CHECK(out["b"][0].as<int64_t>() == 10000);
    CHECK(out["b"][1].as<int64_t>() == 2048);
    CHECK(out["b"][2].as<int64_t>() == 512);
    REQUIRE(out["kib"].is_array());
    CHECK(out["kib"][1].as<double>() == Catch::Approx(2.0));
  }
}

#ifndef XSEL_USE_QUICKJS
TEST_CASE("Steps hardening: ExecScriptsStep ignore_errors works when QuickJS is disabled",
          "[steps][js][hardening]") {
  scraper::ScraperBuilder sb;
  sb.Select("body").ExecScripts("out", true);
  // Empty script set and ignore_errors=true must not throw even when QuickJS is disabled
  CHECK_NOTHROW(sb.scrape_from_string("<body><p>no scripts</p></body>"));
}
#endif
