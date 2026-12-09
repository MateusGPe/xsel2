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
