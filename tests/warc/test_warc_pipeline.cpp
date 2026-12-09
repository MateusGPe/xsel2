#include <catch2/catch_test_macros.hpp>

#include "warc/warc_pipeline.hpp"

#include <jsoncons/json.hpp>

TEST_CASE("parse_status_filter parses 2xx, codes, ranges, and all",
          "[warc][pipeline]") {
  const auto r_2xx = xsel::warc::parse_status_filter("2xx");
  REQUIRE(r_2xx.size() == 1);
  REQUIRE(r_2xx[0].first == 200);
  REQUIRE(r_2xx[0].second == 299);

  const auto r_mix = xsel::warc::parse_status_filter("200, 301-302");
  REQUIRE(r_mix.size() == 2);
  REQUIRE(r_mix[0] == std::pair<int, int>{200, 200});
  REQUIRE(r_mix[1] == std::pair<int, int>{301, 302});

  REQUIRE(xsel::warc::parse_status_filter("all").empty());
  REQUIRE(xsel::warc::parse_status_filter("*").empty());
  REQUIRE(xsel::warc::parse_status_filter("").empty());
  REQUIRE_THROWS(xsel::warc::parse_status_filter("not-a-code"));
  REQUIRE_THROWS(xsel::warc::parse_status_filter("500-200"));
}

TEST_CASE("extract_uri_host extracts lowercase host without port",
          "[warc][pipeline]") {
  REQUIRE(xsel::warc::extract_uri_host("https://Example.COM:8443/foo?a=1") ==
          "example.com");
  REQUIRE(xsel::warc::extract_uri_host("http://sub.domain.org") ==
          "sub.domain.org");
  REQUIRE(xsel::warc::extract_uri_host("https://user:pass@Example.ORG:9000/p") ==
          "example.org");
  REQUIRE(xsel::warc::extract_uri_host("http://[::1]:8080/api") == "::1");
  REQUIRE(xsel::warc::extract_uri_host("urn:uuid:1234").empty());
}

TEST_CASE("matches_warc_filter filters by type, status, MIME, prefix, and host",
          "[warc][pipeline]") {
  xsel::warc::WarcRecord rec;
  rec.warc_type = "response";
  rec.target_uri = "https://example.com/blog/post-1";
  rec.http_status = 200;
  rec.http_content_type = "text/html";

  xsel::warc::WarcFilter filter;
  REQUIRE(xsel::warc::matches_warc_filter(rec, filter));

  filter.host = "example.com";
  filter.url_prefix = "https://example.com/blog/";
  REQUIRE(xsel::warc::matches_warc_filter(rec, filter));

  // Status mismatch
  rec.http_status = 404;
  REQUIRE_FALSE(xsel::warc::matches_warc_filter(rec, filter));
  rec.http_status = 200;

  // MIME mismatch
  rec.http_content_type = "image/png";
  REQUIRE_FALSE(xsel::warc::matches_warc_filter(rec, filter));
  rec.http_content_type = "text/html";

  // Host mismatch
  filter.host = "other.com";
  REQUIRE_FALSE(xsel::warc::matches_warc_filter(rec, filter));
  filter.host.clear();

  // Resource record without HTTP status passes default 2xx filter
  rec.warc_type = "resource";
  rec.http_status = 0;
  REQUIRE(xsel::warc::matches_warc_filter(rec, filter));
}

TEST_CASE("make_warc_envelope and make_warc_error_envelope build expected JSON",
          "[warc][pipeline]") {
  xsel::warc::WarcRecord rec;
  rec.target_uri = "https://example.com/";
  rec.date = "2026-01-01T00:00:00Z";
  rec.record_id = "<urn:uuid:1111>";
  rec.warc_type = "response";
  rec.http_status = 200;
  rec.http_content_type = "text/html";

  jsoncons::json res = jsoncons::json::object();
  res.insert_or_assign("title", "Example");

  const jsoncons::json env = xsel::warc::make_warc_envelope(rec, res);
  REQUIRE(env["url"].as<std::string>() == "https://example.com/");
  REQUIRE(env["date"].as<std::string>() == "2026-01-01T00:00:00Z");
  REQUIRE(env["record_id"].as<std::string>() == "<urn:uuid:1111>");
  REQUIRE(env["warc_type"].as<std::string>() == "response");
  REQUIRE(env["status"].as<int>() == 200);
  REQUIRE(env["content_type"].as<std::string>() == "text/html");
  REQUIRE(env["result"]["title"].as<std::string>() == "Example");

  const jsoncons::json err_env =
      xsel::warc::make_warc_error_envelope(rec, "boom");
  REQUIRE(err_env["error"].as<std::string>() == "boom");
  REQUIRE_FALSE(err_env.contains("result"));
}
