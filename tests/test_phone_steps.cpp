#ifdef XSEL_USE_PHONE

#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include "scraper/steps/phone_backend.hpp"
#include "scraper/steps/type_steps.hpp"
#include <catch2/catch_test_macros.hpp>
#include <lxml2-query.h>
#include <string>
#include <vector>

namespace {

Node dummy_node() { return Node(nullptr); }

} // namespace

TEST_CASE("phone_backend formats US and international numbers", "[phone]") {
  using xsel::phone::Style;

  REQUIRE(xsel::phone::format_phone("(415) 555-2671", "US", Style::E164) ==
          "+14155552671");
  REQUIRE(xsel::phone::format_phone("tel:+1-415-555-2671", "US",
                                    Style::Digits) == "14155552671");
  REQUIRE(xsel::phone::format_phone("415.555.2671 ext. 42", "US",
                                    Style::National) == "(415) 555-2671");
  REQUIRE(xsel::phone::format_phone("1-415-555-2671 x9", "US",
                                    Style::International) == "+1 415-555-2671");

  // Brazil (11-digit mobile with 9th digit)
  REQUIRE(xsel::phone::format_phone("(11) 98765-4321", "BR", Style::E164) ==
          "+5511987654321");
  REQUIRE(xsel::phone::format_phone("+55 11 98765-4321", "US", Style::E164) ==
          "+5511987654321");

  // UK with national trunk prefix '0'
  REQUIRE(xsel::phone::format_phone("020 7946 0958", "GB", Style::E164) ==
          "+442079460958");

  // Invalid inputs
  REQUIRE_FALSE(xsel::phone::format_phone("12345", "US", Style::E164).has_value());
  REQUIRE_FALSE(
      xsel::phone::format_phone("not-a-phone", "US", Style::E164).has_value());
  REQUIRE_FALSE(
      xsel::phone::format_phone("2026-11-30", "US", Style::E164).has_value());
}

TEST_CASE("phone_backend extracts phones from messy text and deduplicates",
          "[phone]") {
  const std::string text =
      "Call us at (415) 555-2671 or +55 11 98765-4321! "
      "Duplicate: 415-555-2671. Order #12345 on 2026-11-30 costs $19.99.";

  const auto deduped =
      xsel::phone::extract_phones(text, "US", xsel::phone::Style::E164, true);
  REQUIRE(deduped == std::vector<std::string>{"+14155552671", "+5511987654321"});

  const auto all =
      xsel::phone::extract_phones(text, "US", xsel::phone::Style::E164, false);
  REQUIRE(all == std::vector<std::string>{"+14155552671", "+5511987654321",
                                          "+14155552671"});
}

TEST_CASE("FormatPhoneStep and ExtractPhonesStep handle values and invalid items",
          "[steps][phone]") {
  jsoncons::json dict = jsoncons::json::object();

  std::vector<std::string> vals = {"(415) 555-2671", "bad", "tel:+14155550100"};
  scraper::FormatPhoneStep("US", "e164", true).apply(dummy_node(), vals, dict);
  REQUIRE(vals == std::vector<std::string>{"+14155552671", "+14155550100"});

  std::vector<std::string> keep_vals = {"(415) 555-2671", "bad"};
  scraper::FormatPhoneStep("US", "e164", false)
      .apply(dummy_node(), keep_vals, dict);
  REQUIRE(keep_vals == std::vector<std::string>{"+14155552671", "bad"});

  std::vector<std::string> raw = {
      "Support: (415) 555-2671, Sales: 415.555.0199, Repeat: +1 415 555 2671"};
  scraper::ExtractPhonesStep("US", "digits", true).apply(dummy_node(), raw, dict);
  REQUIRE(raw == std::vector<std::string>{"14155552671", "14155550199"});
}

TEST_CASE("DSL parses format_phone and extract_phones", "[dsl][phone]") {
  const std::string html = R"(
    <div>
      <p class="contact">Call (415) 555-2671 or +55 11 98765-4321 today!</p>
      <a class="tel" href="tel:+1-415-555-0199">Call</a>
    </div>
  )";
  const std::string dsl = R"(
    contact := Scraper()
      .find("p.contact", Value.Text)
      .extract_phones("US", "e164", true)
      .set("phones")
      .find("a.tel", Value.Attribute, "href")
      .format_phone("US", "national", true)
      .set("primary");
  )";

  scraper::dsl::DslParser parser;
  auto scrapers = parser.parse(dsl);
  REQUIRE(scrapers.contains("contact"));
  auto out = scrapers["contact"].scrape_from_string(html);
  REQUIRE(out["phones"].size() == 2);
  REQUIRE(out["phones"][0].as_string() == "+14155552671");
  REQUIRE(out["phones"][1].as_string() == "+5511987654321");
  REQUIRE(out["primary"].as_string() == "(415) 555-0199");
}

TEST_CASE("Expanded TDD: phone_backend and steps edge cases", "[phone][tdd][edge]") {
  using xsel::phone::Style;

  // Empty, whitespace, and non-phone text
  CHECK_FALSE(xsel::phone::format_phone("", "US", Style::E164).has_value());
  CHECK_FALSE(xsel::phone::format_phone("   ", "US", Style::E164).has_value());
  CHECK_FALSE(xsel::phone::format_phone("not a phone", "US", Style::E164).has_value());
  CHECK(xsel::phone::extract_phones("no numbers 123 here", "US", Style::E164).empty());

  // tel: URI and extension parameter
  const auto tel_e164 =
      xsel::phone::format_phone("tel:+1-415-555-2671", "US", Style::E164);
  CHECK(tel_e164 == "+14155552671");
  const auto ext_e164 =
      xsel::phone::format_phone("415-555-2671 x99", "US", Style::E164);
  CHECK(ext_e164 == "+14155552671");

  // FormatPhoneStep drop_invalid = false keeps invalid items untouched
  std::vector<std::string> vals = {"(415) 555-2671", "invalid"};
  jsoncons::json dict = jsoncons::json::object();
  scraper::FormatPhoneStep("US", "e164", false).apply(dummy_node(), vals, dict);
  REQUIRE(vals.size() == 2);
  CHECK(vals[0] == "+14155552671");
  CHECK(vals[1] == "invalid");

  // Unknown/empty region codes hit find_country_by_region nullptr path
  CHECK_FALSE(xsel::phone::format_phone("415-555-2671", "ZZ", Style::E164).has_value());
  CHECK_FALSE(xsel::phone::format_phone("415-555-2671", "", Style::E164).has_value());
}

#endif // XSEL_USE_PHONE
