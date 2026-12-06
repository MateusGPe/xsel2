#include "common/uri_utils.hpp"
#include <catch2/catch_test_macros.hpp>
#include <string>

TEST_CASE("parse_uri and save_uri round-trip standard and edge-case URIs",
          "[common][uri]") {
  {
    auto u = xsel::common::parse_uri(
        "https://user:pass@example.com:8443/a/b/c?k=1&m=2#frag");
    REQUIRE(u.has_value());
    CHECK(u->scheme == "https");
    CHECK(u->has_authority);
    CHECK(u->userinfo == "user:pass");
    CHECK(u->host == "example.com");
    CHECK(u->port == "8443");
    CHECK(u->path == "/a/b/c");
    CHECK(u->has_query);
    CHECK(u->query == "k=1&m=2");
    CHECK(u->has_fragment);
    CHECK(u->fragment == "frag");
    CHECK(xsel::common::save_uri(*u) ==
          "https://user:pass@example.com:8443/a/b/c?k=1&m=2#frag");
  }

  {
    auto u = xsel::common::parse_uri("http://[::1]:8080/path");
    REQUIRE(u.has_value());
    CHECK(u->scheme == "http");
    CHECK(u->host == "[::1]");
    CHECK(u->port == "8080");
    CHECK(u->path == "/path");
    CHECK(xsel::common::save_uri(*u) == "http://[::1]:8080/path");
  }

  {
    auto u = xsel::common::parse_uri("https://example.com/p?#");
    REQUIRE(u.has_value());
    CHECK(u->has_query);
    CHECK(u->query.empty());
    CHECK(u->has_fragment);
    CHECK(u->fragment.empty());
    CHECK(xsel::common::save_uri(*u) == "https://example.com/p?#");
  }

  {
    auto u = xsel::common::parse_uri(
        "https://example.com/search?filter[a]=1&arr[]=2");
    REQUIRE(u.has_value());
    CHECK(u->query == "filter[a]=1&arr[]=2");
    CHECK(xsel::common::save_uri(*u) ==
          "https://example.com/search?filter[a]=1&arr[]=2");
  }

  {
    auto u = xsel::common::parse_uri("//cdn.example.com/app.js");
    REQUIRE(u.has_value());
    CHECK(u->scheme.empty());
    CHECK(u->has_authority);
    CHECK(u->host == "cdn.example.com");
    CHECK(u->path == "/app.js");
    CHECK(xsel::common::save_uri(*u) == "//cdn.example.com/app.js");
  }

  {
    auto u = xsel::common::parse_uri("mailto:user@example.com");
    REQUIRE(u.has_value());
    CHECK(u->scheme == "mailto");
    CHECK(!u->has_authority);
    CHECK(u->path == "user@example.com");
    CHECK(xsel::common::save_uri(*u) == "mailto:user@example.com");
  }

  CHECK_FALSE(xsel::common::parse_uri("123://bad-scheme").has_value());
  CHECK_FALSE(xsel::common::parse_uri("https://example.com/has space").has_value());
}

TEST_CASE("resolve_uri implements RFC 3986 Section 5.4.1 normal examples",
          "[common][uri]") {
  constexpr std::string_view kBase = "http://a/b/c/d;p?q";

  CHECK(xsel::common::resolve_uri("g:h", kBase) == "g:h");
  CHECK(xsel::common::resolve_uri("g", kBase) == "http://a/b/c/g");
  CHECK(xsel::common::resolve_uri("./g", kBase) == "http://a/b/c/g");
  CHECK(xsel::common::resolve_uri("g/", kBase) == "http://a/b/c/g/");
  CHECK(xsel::common::resolve_uri("/g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("//g", kBase) == "http://g");
  CHECK(xsel::common::resolve_uri("?y", kBase) == "http://a/b/c/d;p?y");
  CHECK(xsel::common::resolve_uri("g?y", kBase) == "http://a/b/c/g?y");
  CHECK(xsel::common::resolve_uri("#s", kBase) == "http://a/b/c/d;p?q#s");
  CHECK(xsel::common::resolve_uri("g#s", kBase) == "http://a/b/c/g#s");
  CHECK(xsel::common::resolve_uri("", kBase) == "http://a/b/c/d;p?q");
  CHECK(xsel::common::resolve_uri("..", kBase) == "http://a/b/");
  CHECK(xsel::common::resolve_uri("../g", kBase) == "http://a/b/g");
  CHECK(xsel::common::resolve_uri("../..", kBase) == "http://a/");
  CHECK(xsel::common::resolve_uri("../../g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("../../../g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("/./g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("/../g", kBase) == "http://a/g");
}
