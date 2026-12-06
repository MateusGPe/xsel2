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
  CHECK_FALSE(xsel::common::parse_uri("://missing-scheme").has_value());
  CHECK_FALSE(xsel::common::parse_uri("a_b://bad-scheme-char").has_value());
  CHECK_FALSE(xsel::common::parse_uri("http://[::1/unclosed").has_value());
  CHECK_FALSE(xsel::common::parse_uri("http://[::1]garbage/p").has_value());
  CHECK_FALSE(xsel::common::parse_uri("http://example.com:abc/p").has_value());
  CHECK_FALSE(xsel::common::parse_uri("http://[::1]:bad/p").has_value());
  CHECK_FALSE(xsel::common::parse_uri("https://example.com/\n").has_value());
  CHECK_FALSE(xsel::common::parse_uri("https://example.com/\x7f").has_value());

  {
    auto u = xsel::common::parse_uri("");
    REQUIRE(u.has_value());
    CHECK(u->scheme.empty());
    CHECK(!u->has_authority);
    CHECK(u->path.empty());
    CHECK(xsel::common::save_uri(*u).empty());
  }

  {
    auto u = xsel::common::parse_uri("http://");
    REQUIRE(u.has_value());
    CHECK(u->scheme == "http");
    CHECK(u->has_authority);
    CHECK(u->host.empty());
    CHECK(xsel::common::save_uri(*u) == "http://");
  }

  {
    auto u = xsel::common::parse_uri("http://example.com:/p");
    REQUIRE(u.has_value());
    CHECK(u->host == "example.com");
    CHECK(u->port.empty());
    CHECK(u->path == "/p");
  }

  {
    auto u = xsel::common::parse_uri("http://u:p@[::1]/p");
    REQUIRE(u.has_value());
    CHECK(u->userinfo == "u:p");
    CHECK(u->host == "[::1]");
    CHECK(u->port.empty());
    CHECK(xsel::common::save_uri(*u) == "http://u:p@[::1]/p");
  }

  {
    auto u = xsel::common::parse_uri("svn+ssh-1.0://host/repo");
    REQUIRE(u.has_value());
    CHECK(u->scheme == "svn+ssh-1.0");
    CHECK(u->host == "host");
    CHECK(u->path == "/repo");
  }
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
  CHECK(xsel::common::resolve_uri("g?y#s", kBase) == "http://a/b/c/g?y#s");
  CHECK(xsel::common::resolve_uri(";x", kBase) == "http://a/b/c/;x");
  CHECK(xsel::common::resolve_uri("g;x", kBase) == "http://a/b/c/g;x");
  CHECK(xsel::common::resolve_uri("g;x?y#s", kBase) == "http://a/b/c/g;x?y#s");
  CHECK(xsel::common::resolve_uri("", kBase) == "http://a/b/c/d;p?q");
  CHECK(xsel::common::resolve_uri(".", kBase) == "http://a/b/c/");
  CHECK(xsel::common::resolve_uri("./", kBase) == "http://a/b/c/");
  CHECK(xsel::common::resolve_uri("..", kBase) == "http://a/b/");
  CHECK(xsel::common::resolve_uri("../", kBase) == "http://a/b/");
  CHECK(xsel::common::resolve_uri("../g", kBase) == "http://a/b/g");
  CHECK(xsel::common::resolve_uri("../..", kBase) == "http://a/");
  CHECK(xsel::common::resolve_uri("../../", kBase) == "http://a/");
  CHECK(xsel::common::resolve_uri("../../g", kBase) == "http://a/g");
}

TEST_CASE("resolve_uri implements RFC 3986 Section 5.4.2 abnormal and edge cases",
          "[common][uri]") {
  constexpr std::string_view kBase = "http://a/b/c/d;p?q";

  CHECK(xsel::common::resolve_uri("../../../g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("../../../../g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("/./g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("/../g", kBase) == "http://a/g");
  CHECK(xsel::common::resolve_uri("g.", kBase) == "http://a/b/c/g.");
  CHECK(xsel::common::resolve_uri(".g", kBase) == "http://a/b/c/.g");
  CHECK(xsel::common::resolve_uri("g..", kBase) == "http://a/b/c/g..");
  CHECK(xsel::common::resolve_uri("..g", kBase) == "http://a/b/c/..g");
  CHECK(xsel::common::resolve_uri("./../g", kBase) == "http://a/b/g");
  CHECK(xsel::common::resolve_uri("./g/.", kBase) == "http://a/b/c/g/");
  CHECK(xsel::common::resolve_uri("g/./h", kBase) == "http://a/b/c/g/h");
  CHECK(xsel::common::resolve_uri("g/../h", kBase) == "http://a/b/c/h");
  CHECK(xsel::common::resolve_uri("g;x=1/./y", kBase) == "http://a/b/c/g;x=1/y");
  CHECK(xsel::common::resolve_uri("g;x=1/../y", kBase) == "http://a/b/c/y");
  CHECK(xsel::common::resolve_uri("g?y/./x", kBase) == "http://a/b/c/g?y/./x");
  CHECK(xsel::common::resolve_uri("g?y/../x", kBase) == "http://a/b/c/g?y/../x");
  CHECK(xsel::common::resolve_uri("g#s/./x", kBase) == "http://a/b/c/g#s/./x");
  CHECK(xsel::common::resolve_uri("g#s/../x", kBase) == "http://a/b/c/g#s/../x");
  CHECK(xsel::common::resolve_uri("http:g", kBase) == "http:g");

  // Empty ref strips base fragment per RFC 3986 Section 5.2.2
  CHECK(xsel::common::resolve_uri("", "http://a/b/c/d;p?q#old") ==
        "http://a/b/c/d;p?q");
  // Base with authority and empty path merges with leading '/'
  CHECK(xsel::common::resolve_uri("g", "http://a") == "http://a/g");
  // Empty base or unparseable input returns ref verbatim
  CHECK(xsel::common::resolve_uri("/rel", "") == "/rel");
  CHECK(xsel::common::resolve_uri("has space", kBase) == "has space");
}
