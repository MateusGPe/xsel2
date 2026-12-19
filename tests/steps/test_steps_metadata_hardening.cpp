#include "scraper/scraper.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include <catch2/catch_test_macros.hpp>
#include <string>

TEST_CASE("Metadata steps hardening: COinS edge cases and array promotion",
          "[steps][metadata][hardening]") {
  // Arrange
  const std::string html = R"(
    <html><body>
      <span class="Z3988" title="ctx_ver=Z39.88-2004&amp;rft.au=Alice+Smith&amp;rft.au=Bob&amp;rft_id=urn:1&amp;rft.btitle=Test%20Book&amp;empty=&amp;=nokey"></span>
      <span class="other Z3988-extra" title="rft.btitle=Ignored"></span>
    </body></html>
  )";

  // Act
  scraper::ScraperBuilder sb;
  sb.Select("body").Coins("coins", {}, "spec");
  const auto out = sb.scrape_from_string(html);

  // Assert
  REQUIRE(out.contains("coins"));
  REQUIRE(out["coins"].is_array());
  REQUIRE(out["coins"].size() == 1);
  const auto &item = out["coins"][0];
  CHECK(item["ctx_ver"].as<std::string>() == "Z39.88-2004");
  REQUIRE(item["rft_id"].is_array());
  CHECK(item["rft_id"].size() == 1);
  CHECK(item["rft_id"][0].as<std::string>() == "urn:1");
  REQUIRE(item["rft"]["au"].is_array());
  CHECK(item["rft"]["au"].size() == 2);
  CHECK(item["rft"]["btitle"].as<std::string>() == "Test Book");
}

TEST_CASE("Metadata steps hardening: Microformats2 deep nesting and empty props",
          "[steps][metadata][hardening]") {
  // Arrange: 80 nested divs (> kMaxMf2Depth = 64) inside an h-entry
  std::string deep_open;
  std::string deep_close;
  for (int i = 0; i < 80; ++i) {
    deep_open += "<div>";
    deep_close += "</div>";
  }
  const std::string html =
      "<html><body><article class=\"h-entry\">"
      "<h1 class=\"p-name\">  Title  </h1>"
      "<a class=\"u-url\" href=\"/post/1\">link</a>" +
      deep_open + "<span class=\"p-summary\">TooDeep</span>" + deep_close +
      "</article></body></html>";

  // Act
  scraper::ScraperBuilder sb;
  sb.Select("body").Microformats("mf2", "https://example.com/blog/", {}, "spec");
  const auto out = sb.scrape_from_string(html);

  // Assert
  REQUIRE(out.contains("mf2"));
  REQUIRE(out["mf2"]["items"].size() == 1);
  const auto &props = out["mf2"]["items"][0]["properties"];
  REQUIRE(props.contains("name"));
  CHECK(props["name"][0].as<std::string>() == "Title");
  REQUIRE(props.contains("url"));
  CHECK(props["url"][0].as<std::string>() == "https://example.com/post/1");
  CHECK_FALSE(props.contains("summary"));
}

TEST_CASE("Metadata steps hardening: RDFa deep nesting and prefix resolution",
          "[steps][metadata][hardening]") {
  // Arrange
  std::string deep_open;
  std::string deep_close;
  for (int i = 0; i < 80; ++i) {
    deep_open += "<div>";
    deep_close += "</div>";
  }
  const std::string html =
      "<html><body prefix=\"ex: https://example.org/ns#\">"
      "<div typeof=\"schema:Article\" about=\"/art/1\">"
      "<span property=\"ex:headline\">Hello</span>" +
      deep_open + "<span property=\"ex:deep\">Skipped</span>" + deep_close +
      "</div></body></html>";

  // Act
  scraper::ScraperBuilder sb;
  sb.Select("body").Rdfa("rdfa", true, "https://example.org/", {}, "spec");
  const auto out = sb.scrape_from_string(html);

  // Assert
  REQUIRE(out.contains("rdfa"));
  REQUIRE(out["rdfa"].is_array());
  REQUIRE(out["rdfa"].size() == 1);
  const auto &item = out["rdfa"][0];
  CHECK(item["@id"].as<std::string>() == "https://example.org/art/1");
  CHECK(item["https://example.org/ns#headline"].as<std::string>() == "Hello");
  CHECK_FALSE(item.contains("https://example.org/ns#deep"));
}

TEST_CASE("Metadata steps hardening: FormatMetadataStep academic profile",
          "[steps][metadata][hardening]") {
  // Arrange
  const std::string html = R"(
    <html><head>
      <meta name="citation_title" content="Paper Title">
      <meta name="citation_author" content="Author A">
      <meta name="citation_author" content="Author B">
      <meta name="citation_doi" content="10.1000/xyz">
    </head><body></body></html>
  )";

  // Act
  scraper::ScraperBuilder sb;
  sb.Select("html").ExtractMeta("meta", true, {}, true, "spec", true,
                                "https://example.com/");
  sb.FormatMetadata("citation", "meta", "paper");
  const auto out = sb.scrape_from_string(html);

  // Assert
  REQUIRE(out.contains("paper"));
  CHECK(out["paper"]["title"].as<std::string>() == "Paper Title");
  CHECK(out["paper"]["doi"].as<std::string>() == "10.1000/xyz");
  REQUIRE(out["paper"]["authors"].is_array());
  CHECK(out["paper"]["authors"].size() == 2);
}

TEST_CASE("CoinsStep edge branches: book, dissertation, patent, fallbacks, authors, and DOI",
          "[steps][coins][branch]") {
  const std::string html = R"(
    <div>
      <span class="Z3988" title="rft_val_fmt=info:ofi/fmt:kev:mtx:book&rft.btitle=Book+Title&rft.aulast=Doe&rft.spage=10&rft.epage=25&rft_id=info:doi/10.1000/abc&rft_id=urn:isbn:123"></span>
      <span class="Z3988" title="rft_val_fmt=info:ofi/fmt:kev:mtx:dissertation&rft.title=Thesis&rft.au=Alice&rft.spage=5"></span>
      <span class="Z3988" title="rft_val_fmt=info:ofi/fmt:kev:mtx:patent&rft.atitle=Invention&rft.btitle=PatBook&rft.aulast=Smith&rft.aufirst=Bob"></span>
      <span class="Z3988" title="rft_val_fmt=info:ofi/fmt:kev:mtx:journal&rft.atitle=Art&rft.stitle=JShort&rft.au=One&rft.au=Two"></span>
      <span class="Z3988" title="   "></span>
    </div>
  )";

  scraper::ScraperBuilder sb;
  sb.Select("div").Coins("items", {}, "common").Select("div").Coins("raw", {}, "spec");
  const auto out = sb.scrape_from_string(html);

  REQUIRE(out["items"].is_array());
  REQUIRE(out["items"].size() == 4);
  CHECK(out["items"][0]["type"].as<std::string>() == "book");
  CHECK(out["items"][0]["title"].as<std::string>() == "Book Title");
  CHECK(out["items"][0]["pages"].as<std::string>() == "10-25");
  CHECK(out["items"][0]["doi"].as<std::string>() == "10.1000/abc");
  CHECK(out["items"][0]["authors"][0].as<std::string>() == "Doe");

  CHECK(out["items"][1]["type"].as<std::string>() == "dissertation");
  CHECK(out["items"][1]["title"].as<std::string>() == "Thesis");
  CHECK(out["items"][1]["pages"].as<std::string>() == "5");
  CHECK(out["items"][1]["authors"][0].as<std::string>() == "Alice");

  CHECK(out["items"][2]["type"].as<std::string>() == "patent");
  CHECK(out["items"][2]["container_title"].as<std::string>() == "PatBook");
  CHECK(out["items"][2]["authors"][0].as<std::string>() == "Smith, Bob");

  CHECK(out["items"][3]["type"].as<std::string>() == "article");
  CHECK(out["items"][3]["container_title"].as<std::string>() == "JShort");
  CHECK(out["items"][3]["authors"].size() == 2);

  REQUIRE(out["raw"].is_array());
  CHECK(out["raw"].size() == 4);
}
