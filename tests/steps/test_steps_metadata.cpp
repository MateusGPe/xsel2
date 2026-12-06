#include "common/json_utils.hpp"
#include "digger/digger.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#include "scraper/steps/block_steps.hpp"
#include "scraper/steps/dict_steps.hpp"
#include "scraper/steps/dom_steps.hpp"
#include "scraper/steps/json_steps.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/regex_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <lxml2-query.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "steps_test_helpers.hpp"

TEST_CASE("Extraction steps edge cases: dl, forms, microdata, links, media, readability") {
  const std::string html = R"(
    <html><body>
      <dl>
        <div><dt>  Key One </dt><dt>Key Two</dt><dd> Shared </dd></div>
      </dl>
      <form action="/submit" method="post">
        <input type="hidden" name="csrf" value="tok">
        <input type="text" name="user" required>
        <select name="role"><option value="a" selected>Admin</option></select>
      </form>
      <div itemscope itemtype="https://schema.org/Person" itemref="extra">
        <span itemprop="name">Alice</span>
      </div>
      <span id="extra" itemprop="url" content="https://example.com/alice"></span>
      <a href="/p1">One</a><a href="/p1">Dup</a>
      <img src="/img.png" srcset="/img-1x.png 1x, /img-2x.png 2x" alt="Pic">
      <article><p>This is a sufficiently long paragraph with meaningful content for readability extraction to pick it up cleanly.</p></article>
    </body></html>
  )";

  scraper::ScraperBuilder s_dl;
  s_dl.Select("dl").Dl("dl", /*normalize_keys=*/true, /*trim_values=*/true);
  auto out_dl = s_dl.scrape_from_string(html);
  CHECK(out_dl["dl"]["key_one"].as<std::string>() == "Shared");
  CHECK(out_dl["dl"]["key_two"].as<std::string>() == "Shared");

  scraper::ScraperBuilder s_forms;
  s_forms.Select("body").Forms("forms", /*include_hidden=*/false,
                               /*include_options=*/true,
                               "https://example.com/base/");
  auto out_forms = s_forms.scrape_from_string(html);
  REQUIRE(out_forms["forms"].size() == 1);
  CHECK(out_forms["forms"][0]["action"].as<std::string>() ==
        "https://example.com/submit");
  CHECK(out_forms["forms"][0]["fields"].size() == 2);

  scraper::ScraperBuilder s_links;
  s_links.Select("body").ExtractLinks("links", "https://example.com",
                                      /*unique=*/true);
  auto out_links = s_links.scrape_from_string(html);
  REQUIRE(out_links["links"]["links"].size() == 1);
  CHECK(out_links["links"]["links"][0]["href"].as<std::string>() ==
        "https://example.com/p1");
}

TEST_CASE("CoinsStep parses OpenURL Z39.88 KEV in spec and common formats",
          "[steps][metadata][coins]") {
  const std::string html = R"(
    <html><body>
      <span class="other Z3988"
            title="ctx_ver=Z39.88-2004&amp;rft_val_fmt=info%3Aofi%2Ffmt%3Akev%3Amtx%3Ajournal&amp;rfr_id=info%3Asid%2Focoins.info%3Agenerator&amp;rft.genre=article&amp;rft.atitle=The+Structure+of+DNA&amp;rft.jtitle=Nature&amp;rft.aulast=Watson&amp;rft.aufirst=James&amp;rft.au=Watson%2C+James&amp;rft.au=Crick%2C+Francis&amp;rft.date=1953&amp;rft.volume=171&amp;rft.issue=4356&amp;rft.spage=737&amp;rft.epage=738&amp;rft.issn=0028-0836&amp;rft_id=info%3Adoi%2F10.1038%2F171737a0&amp;rft_id=info%3Apmid%2F13054692"></span>
      <span class="Z3988"
            title="ctx_ver=Z39.88-2004&amp;rft_val_fmt=info%3Aofi%2Ffmt%3Akev%3Amtx%3Abook&amp;rft.btitle=The%20Art%20of%20Computer%20Programming&amp;rft.au=Knuth%2C%20Donald&amp;rft.date=1968&amp;rft.isbn=0-201-03801-3"></span>
    </body></html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getNativeRoot());
  auto body = root.front().value();

  // Spec format (Z39.88 ContextObject)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::CoinsStep("coins", {}, "spec").apply(body, vals, dict);
    REQUIRE(dict.contains("coins"));
    REQUIRE(dict["coins"].size() == 2);

    const auto &c0 = dict["coins"][0];
    CHECK(c0["ctx_ver"].as<std::string>() == "Z39.88-2004");
    CHECK(c0["rft_val_fmt"].as<std::string>() == "info:ofi/fmt:kev:mtx:journal");
    CHECK(c0["rfr_id"].as<std::string>() == "info:sid/ocoins.info:generator");
    REQUIRE(c0["rft_id"].size() == 2);
    CHECK(c0["rft_id"][0].as<std::string>() == "info:doi/10.1038/171737a0");
    CHECK(c0["rft"]["atitle"].as<std::string>() == "The Structure of DNA");
    CHECK(c0["rft"]["jtitle"].as<std::string>() == "Nature");
    REQUIRE(c0["rft"]["au"].size() == 2);
    CHECK(c0["rft"]["au"][0].as<std::string>() == "Watson, James");
    CHECK(c0["rft"]["au"][1].as<std::string>() == "Crick, Francis");
    CHECK(c0["rft"]["spage"].as<std::string>() == "737");
    CHECK(c0["rft"]["epage"].as<std::string>() == "738");
  }

  // Common format (normalized bibliographic object)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::CoinsStep("coins", {}, "common").apply(body, vals, dict);
    REQUIRE(dict["coins"].size() == 2);

    const auto &c0 = dict["coins"][0];
    CHECK(c0["type"].as<std::string>() == "article");
    CHECK(c0["title"].as<std::string>() == "The Structure of DNA");
    CHECK(c0["container_title"].as<std::string>() == "Nature");
    CHECK(c0["date"].as<std::string>() == "1953");
    CHECK(c0["volume"].as<std::string>() == "171");
    CHECK(c0["issue"].as<std::string>() == "4356");
    CHECK(c0["pages"].as<std::string>() == "737-738");
    CHECK(c0["issn"].as<std::string>() == "0028-0836");
    CHECK(c0["doi"].as<std::string>() == "10.1038/171737a0");
    REQUIRE(c0["authors"].size() == 2);

    const auto &c1 = dict["coins"][1];
    CHECK(c1["type"].as<std::string>() == "book");
    CHECK(c1["title"].as<std::string>() == "The Art of Computer Programming");
    CHECK(c1["isbn"].as<std::string>() == "0-201-03801-3");
  }
}

TEST_CASE("MicroformatsStep parses mf2json spec and common formats",
          "[steps][metadata][microformats]") {
  const std::string html = R"(
    <html>
      <head>
        <link rel="me" href="https://social.example.com/@ada">
        <link rel="webmention" href="/webmention">
      </head>
      <body>
        <article class="h-entry">
          <h1 class="p-name">Hello IndieWeb</h1>
          <time class="dt-published" datetime="2026-11-28T10:00:00Z">Nov 28</time>
          <div class="p-author h-card">
            <span class="p-name">Ada Lovelace</span>
            <a class="u-url" href="/authors/ada">Profile</a>
            <img class="u-photo" src="/img/ada.png" alt="Ada">
          </div>
          <div class="e-content"><p>Body <b>text</b></p></div>
          <div class="p-summary">
            <span class="value">Short</span> <span class="value">summary</span>
          </div>
          <div class="h-card">
            <span class="p-name">Mentioned Person</span>
          </div>
        </article>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getNativeRoot());
  auto html_node = root.front().value();

  // Canonical mf2json spec format
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::MicroformatsStep("mf2", "https://example.com/posts/1", {}, "spec")
        .apply(html_node, vals, dict);
    REQUIRE(dict.contains("mf2"));
    const auto &mf = dict["mf2"];
    REQUIRE(mf["items"].size() == 1);

    const auto &entry = mf["items"][0];
    REQUIRE(entry["type"].size() == 1);
    CHECK(entry["type"][0].as<std::string>() == "h-entry");
    CHECK(entry["properties"]["name"][0].as<std::string>() == "Hello IndieWeb");
    CHECK(entry["properties"]["published"][0].as<std::string>() ==
          "2026-11-28T10:00:00Z");
    CHECK(entry["properties"]["summary"][0].as<std::string>() == "Shortsummary");

    // Nested p-author h-card
    const auto &author = entry["properties"]["author"][0];
    CHECK(author["type"][0].as<std::string>() == "h-card");
    CHECK(author["properties"]["name"][0].as<std::string>() == "Ada Lovelace");
    CHECK(author["properties"]["url"][0].as<std::string>() ==
          "https://example.com/authors/ada");
    CHECK(author["properties"]["photo"][0].as<std::string>() ==
          "https://example.com/img/ada.png");

    // Embedded e-content
    const auto &content = entry["properties"]["content"][0];
    CHECK(content["value"].as<std::string>() == "Body text");
    CHECK(content["html"].as<std::string>().find("<b>text</b>") !=
          std::string::npos);

    // Unattached nested h-card goes to children
    REQUIRE(entry["children"].size() == 1);
    CHECK(entry["children"][0]["type"][0].as<std::string>() == "h-card");
    CHECK(entry["children"][0]["properties"]["name"][0].as<std::string>() ==
          "Mentioned Person");

    // Document rels
    CHECK(mf["rels"]["me"][0].as<std::string>() ==
          "https://social.example.com/@ada");
    CHECK(mf["rels"]["webmention"][0].as<std::string>() ==
          "https://example.com/webmention");
  }

  // Common format (unwrapped single-element property arrays)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::MicroformatsStep("mf2", "https://example.com/posts/1", {},
                              "common")
        .apply(html_node, vals, dict);
    const auto &entry = dict["mf2"]["items"][0];
    CHECK(entry["type"].as<std::string>() == "h-entry");
    CHECK(entry["name"].as<std::string>() == "Hello IndieWeb");
    CHECK(entry["author"]["name"].as<std::string>() == "Ada Lovelace");
  }
}

TEST_CASE("RdfaStep parses W3C RDFa 1.1 Core and Lite in spec and common formats",
          "[steps][metadata][rdfa]") {
  const std::string html = R"(
    <html>
      <body vocab="https://schema.org/" prefix="ex: https://example.org/ns#">
        <article typeof="Article" resource="#post-1">
          <h1 property="headline">RDFa 1.1 Guide</h1>
          <time property="datePublished" datetime="2026-11-28">Nov 28, 2026</time>
          <span property="wordCount" datatype="xsd:integer" content="1200">1,200 words</span>
          <a property="url" href="/articles/rdfa">Permalink</a>
          <div property="author" typeof="Person" about="https://example.com/ada">
            <span property="name">Ada Lovelace</span>
            <span property="ex:role">Mathematician</span>
          </div>
        </article>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getNativeRoot());
  auto body = root.front().value();

  // Spec format (JSON-LD-compatible RDFa graph nodes)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::RdfaStep("rdfa", /*resolve_urls=*/true, "https://example.com/", {},
                      "spec")
        .apply(body, vals, dict);
    REQUIRE(dict.contains("rdfa"));
    REQUIRE(dict["rdfa"].size() == 1);

    const auto &art = dict["rdfa"][0];
    CHECK(art["@id"].as<std::string>() == "https://example.com/#post-1");
    CHECK(art["@type"].as<std::string>() == "https://schema.org/Article");
    CHECK(art["https://schema.org/headline"].as<std::string>() ==
          "RDFa 1.1 Guide");
    CHECK(art["https://schema.org/datePublished"].as<std::string>() ==
          "2026-11-28");
    CHECK(art["https://schema.org/wordCount"]["@value"].as<std::string>() ==
          "1200");
    CHECK(art["https://schema.org/wordCount"]["@type"].as<std::string>() ==
          "http://www.w3.org/2001/XMLSchema#integer");
    CHECK(art["https://schema.org/url"].as<std::string>() ==
          "https://example.com/articles/rdfa");

    const auto &author = art["https://schema.org/author"];
    CHECK(author["@id"].as<std::string>() == "https://example.com/ada");
    CHECK(author["@type"].as<std::string>() == "https://schema.org/Person");
    CHECK(author["https://schema.org/name"].as<std::string>() ==
          "Ada Lovelace");
    CHECK(author["https://example.org/ns#role"].as<std::string>() ==
          "Mathematician");
  }

  // Common format (compact short names, unwrapped typed literals)
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::RdfaStep("rdfa", /*resolve_urls=*/true, "https://example.com/", {},
                      "common")
        .apply(body, vals, dict);
    REQUIRE(dict["rdfa"].size() == 1);
    const auto &art = dict["rdfa"][0];
    CHECK(art["type"].as<std::string>() == "Article");
    CHECK(art["headline"].as<std::string>() == "RDFa 1.1 Guide");
    CHECK(art["wordCount"].as<std::string>() == "1200");
    CHECK(art["author"]["name"].as<std::string>() == "Ada Lovelace");
  }
}

TEST_CASE("ExtractMetaStep, MicrodataStep, ExtractLinksStep spec and common formats",
          "[steps][metadata][meta_spec]") {
  const std::string html = R"(
    <html lang="en" dir="ltr">
      <head>
        <meta charset="utf-8">
        <title>  Spec Metadata Test  </title>
        <meta name="description" content="A comprehensive metadata test.">
        <meta name="keywords" content="html, metadata, standards">
        <meta name="referrer" content="strict-origin-when-cross-origin">
        <meta name="color-scheme" content="light dark">
        <meta name="theme-color" content="#0f172a">
        <meta name="robots" content="noindex, noai, noimageai, max-snippet:150">
        <meta name="geo.position" content="-23.5505;-46.6333">
        <meta name="geo.placename" content="Sao Paulo">
        <meta name="ICBM" content="-23.5505, -46.6333">
        <meta name="RATING" content="RTA-5042-1996-1400-1577-RTA">
        <meta http-equiv="Content-Security-Policy" content="default-src 'self'">

        <meta property="og:title" content="OG Title">
        <meta property="og:type" content="article">
        <meta property="og:url" content="/articles/test">
        <meta property="og:image" content="/img/1.jpg">
        <meta property="og:image:width" content="1200">
        <meta property="og:image:height" content="630">
        <meta property="og:image:alt" content="First image">
        <meta property="og:image" content="/img/2.jpg">
        <meta property="og:image:width" content="800">
        <meta property="og:locale:alternate" content="pt_BR">
        <meta property="og:locale:alternate" content="es_ES">
        <meta property="article:tag" content="cpp">
        <meta property="article:tag" content="web">

        <meta name="twitter:card" content="summary_large_image">
        <meta name="twitter:site" content="@xsel2">
        <meta name="twitter:app:name:iphone" content="XselReader">

        <meta name="DC.title" content="DC Spec Title">
        <meta name="DC.creator" content="Ada Lovelace">
        <meta name="DC.creator" content="Alan Turing">
        <meta name="DCTERMS.created" content="2026-11-28">

        <meta name="citation_title" content="Scholarly Paper">
        <meta name="citation_author" content="Lovelace, Ada">
        <meta name="citation_author" content="Turing, Alan">
        <meta name="citation_doi" content="10.1000/test">

        <meta name="prism.publicationName" content="Tech Journal">
        <meta name="prism.volume" content="42">
        <meta name="eprints.title" content="Repo Paper">
        <meta name="eprints.creators_name" content="Ada Lovelace">
        <meta name="bepress_citation_title" content="BE Press Paper">

        <link rel="canonical" href="/articles/test">
        <link rel="alternate" type="application/rss+xml" title="RSS" href="/feed.xml">
        <link rel="alternate" type="application/json+oembed" title="oEmbed" href="/oembed.json">
        <link rel="manifest" href="/manifest.webmanifest">
        <link rel="search" type="application/opensearchdescription+xml" title="Search" href="/opensearch.xml">
        <link rel="webmention" href="/webmention">
        <link rel="monetization" href="https://wallet.example/ada">
        <link rel="me license" href="https://example.com/ada">
      </head>
      <body>
        <div itemscope itemtype="https://schema.org/Person" itemref="extra">
          <span itemprop="name">Alice</span>
        </div>
        <a id="extra" itemprop="url" href="/alice"></a>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  QueryResult root(doc.getNativeRoot());
  auto html_node = root.front().value();

  // 1. ExtractMetaStep format="spec"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractMetaStep("meta", true, {}, false, "spec", true,
                             "https://example.com/")
        .apply(html_node, vals, dict);
    REQUIRE(dict.contains("meta"));
    const auto &m = dict["meta"];

    CHECK(m["html"]["title"].as<std::string>() == "Spec Metadata Test");
    CHECK(m["html"]["charset"].as<std::string>() == "utf-8");
    CHECK(m["html"]["lang"].as<std::string>() == "en");
    CHECK(m["html"]["dir"].as<std::string>() == "ltr");
    CHECK(m["html"]["referrer"].as<std::string>() ==
          "strict-origin-when-cross-origin");
    CHECK(m["html"]["color_scheme"].as<std::string>() == "light dark");

    // OGP structured image array
    REQUIRE(m["open_graph"]["images"].size() == 2);
    CHECK(m["open_graph"]["images"][0]["url"].as<std::string>() ==
          "https://example.com/img/1.jpg");
    CHECK(m["open_graph"]["images"][0]["width"].as<int>() == 1200);
    CHECK(m["open_graph"]["images"][0]["alt"].as<std::string>() ==
          "First image");
    CHECK(m["open_graph"]["images"][1]["url"].as<std::string>() ==
          "https://example.com/img/2.jpg");
    CHECK(m["open_graph"]["images"][1]["width"].as<int>() == 800);
    REQUIRE(m["open_graph"]["locale_alternate"].size() == 2);
    REQUIRE(m["open_graph"]["article"]["tag"].size() == 2);

    // Twitter
    CHECK(m["twitter"]["card"].as<std::string>() == "summary_large_image");
    CHECK(m["twitter"]["app"]["iphone"]["name"].as<std::string>() ==
          "XselReader");

    // Dublin Core, Highwire, PRISM, Eprints
    REQUIRE(m["dublin_core"]["creator"].size() == 2);
    CHECK(m["dublin_core"]["created"].as<std::string>() == "2026-11-28");
    REQUIRE(m["highwire"]["citation_author"].size() == 2);
    CHECK(m["highwire"]["citation_doi"].as<std::string>() == "10.1000/test");
    CHECK(m["prism"]["publicationName"].as<std::string>() == "Tech Journal");
    CHECK(m["eprints"]["title"].as<std::string>() == "Repo Paper");
    CHECK(m["eprints"]["bepress_citation_title"].as<std::string>() ==
          "BE Press Paper");

    // Robots, Geo, PICS/RTA, Security
    CHECK(m["robots"]["directives"]["noindex"].as<bool>() == true);
    CHECK(m["robots"]["directives"]["noai"].as<bool>() == true);
    CHECK(m["robots"]["directives"]["noimageai"].as<bool>() == true);
    CHECK(m["robots"]["directives"]["max_snippet"].as<int>() == 150);
    CHECK(m["geo"]["position"]["lat"].as<double>() == -23.5505);
    CHECK(m["geo"]["position"]["lon"].as<double>() == -46.6333);
    CHECK(m["pics_rta"]["is_rta"].as<bool>() == true);
    CHECK(m["security"]["content_security_policy"].as<std::string>() ==
          "default-src 'self'");

    // IANA link relations & discovery
    CHECK(m["links"]["canonical"].as<std::string>() ==
          "https://example.com/articles/test");
    CHECK(m["links"]["manifest"].as<std::string>() ==
          "https://example.com/manifest.webmanifest");
    CHECK(m["links"]["webmention"].as<std::string>() ==
          "https://example.com/webmention");
    CHECK(m["links"]["monetization"][0].as<std::string>() ==
          "https://wallet.example/ada");
    CHECK(m["links"]["feeds"][0]["href"].as<std::string>() ==
          "https://example.com/feed.xml");
    CHECK(m["links"]["oembed"][0]["href"].as<std::string>() ==
          "https://example.com/oembed.json");
    CHECK(m["links"]["opensearch"][0]["href"].as<std::string>() ==
          "https://example.com/opensearch.xml");
    CHECK(m["links"]["rels"]["me"][0].as<std::string>() ==
          "https://example.com/ada");
    CHECK(m["links"]["rels"]["license"][0].as<std::string>() ==
          "https://example.com/ada");
  }

  // 2. ExtractMetaStep format="common"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractMetaStep("meta", true, {}, false, "common", true,
                             "https://example.com/")
        .apply(html_node, vals, dict);
    const auto &c = dict["meta"];
    CHECK(c["title"].as<std::string>() == "OG Title");
    CHECK(c["description"].as<std::string>() ==
          "A comprehensive metadata test.");
    CHECK(c["canonical"].as<std::string>() ==
          "https://example.com/articles/test");
    CHECK(c["image"].as<std::string>() == "https://example.com/img/1.jpg");
    REQUIRE(c["keywords"].size() == 3);
  }

  // 3. MicrodataStep format="spec"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::MicrodataStep("md", true, "https://example.com/", {}, "spec")
        .apply(html_node, vals, dict);
    REQUIRE(dict["md"]["items"].size() == 1);
    CHECK(dict["md"]["items"][0]["type"][0].as<std::string>() ==
          "https://schema.org/Person");
    CHECK(dict["md"]["items"][0]["properties"]["name"][0].as<std::string>() ==
          "Alice");
    CHECK(dict["md"]["items"][0]["properties"]["url"][0].as<std::string>() ==
          "https://example.com/alice");
  }

  // 4. ExtractLinksStep format="spec"
  {
    std::vector<std::string> vals;
    jsoncons::json dict = jsoncons::json::object();
    scraper::ExtractLinksStep("links", "https://example.com/", true, true, {},
                              "spec")
        .apply(html_node, vals, dict);
    CHECK(dict["links"]["rels"]["me"][0].as<std::string>() ==
          "https://example.com/ada");
    CHECK(dict["links"]["discovery"]["feeds"][0]["href"].as<std::string>() ==
          "https://example.com/feed.xml");
    CHECK(dict["links"]["discovery"]["webmention"].as<std::string>() ==
          "https://example.com/webmention");
  }
}

TEST_CASE("FormatMetadataStep post-processes metadata into spec/common/domain profiles",
          "[steps][metadata][format_metadata]") {
  jsoncons::json raw_dict = jsoncons::json::object();
  jsoncons::json raw_meta = jsoncons::json::object();
  raw_meta.insert_or_assign("title", "Post-Processed Title");
  raw_meta.insert_or_assign("description", "Raw meta description.");
  raw_meta.insert_or_assign("canonical", "https://example.com/post");
  raw_meta.insert_or_assign("og:title", "OG Post Title");
  raw_meta.insert_or_assign("og:image", "https://example.com/og.png");
  raw_meta.insert_or_assign("og:image:width", "1200");
  raw_meta.insert_or_assign("DC.title", "DC Post Title");
  raw_meta.insert_or_assign("DC.creator", "Ada Lovelace");
  raw_meta.insert_or_assign("citation_title", "Academic Paper");
  raw_meta.insert_or_assign("citation_doi", "10.1000/pp");
  raw_meta.insert_or_assign("prism.volume", "9");
  raw_meta.insert_or_assign("robots", "noindex, noai");
  raw_dict.insert_or_assign("meta", std::move(raw_meta));

  std::vector<std::string> vals;

  // 1. "spec" profile -> target_key="spec_meta"
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("spec", "meta", "spec_meta")
        .apply(dummy_node(), vals, d);
    REQUIRE(d.contains("spec_meta"));
    CHECK(d["spec_meta"]["open_graph"]["images"][0]["width"].as<int>() ==
          1200);
    CHECK(d["spec_meta"]["links"]["canonical"].as<std::string>() ==
          "https://example.com/post");
  }

  // 2. "common" profile (in-place on "meta")
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("common", "meta", "")
        .apply(dummy_node(), vals, d);
    CHECK(d["meta"]["title"].as<std::string>() == "OG Post Title");
    CHECK(d["meta"]["image"].as<std::string>() == "https://example.com/og.png");
  }

  // 3. "ogp" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("ogp", "meta", "ogp")
        .apply(dummy_node(), vals, d);
    CHECK(d["ogp"]["title"].as<std::string>() == "OG Post Title");
    CHECK(d["ogp"]["images"][0]["url"].as<std::string>() ==
          "https://example.com/og.png");
  }

  // 4. "dublin_core" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("dublin_core", "meta", "dc")
        .apply(dummy_node(), vals, d);
    CHECK(d["dc"]["title"].as<std::string>() == "DC Post Title");
    CHECK(d["dc"]["creator"][0].as<std::string>() == "Ada Lovelace");
  }

  // 5. "citation" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("citation", "meta", "cit")
        .apply(dummy_node(), vals, d);
    CHECK(d["cit"]["title"].as<std::string>() == "Academic Paper");
    CHECK(d["cit"]["doi"].as<std::string>() == "10.1000/pp");
    CHECK(d["cit"]["volume"].as<std::string>() == "9");
  }

  // 6. "robots" profile
  {
    jsoncons::json d = raw_dict;
    scraper::FormatMetadataStep("robots", "meta", "rob")
        .apply(dummy_node(), vals, d);
    CHECK(d["rob"]["directives"]["noindex"].as<bool>() == true);
    CHECK(d["rob"]["directives"]["noai"].as<bool>() == true);
  }
}

TEST_CASE("metadata steps tolerate empty and malformed documents", "[steps][metadata][edge]") {
  for (const char *step : {"extract_meta()", "microdata()", "extract_links()"}) {
    INFO("step=" << step);
    scraper::dsl::DslParser parser;
    auto s = parser.parse(std::string("s = Scraper() | $(\"body\") { html | ") + step + " -> \"m\" };");
    auto &sc = s.at("s");
    CHECK_NOTHROW((void)sc.scrape_from_string(""));
    CHECK_NOTHROW((void)sc.scrape_from_string("<body><meta itemprop=></body>"));
    CHECK_NOTHROW((void)sc.scrape_from_string("<body><a href='http://[bad'>x</a></body>"));
  }
}

TEST_CASE("Structured data edge cases: table colspan/dup headers, dl, forms, microdata, parse_date",
          "[steps][structured][edge]") {
  scraper::dsl::DslParser parser;

  SECTION("table colspan, duplicate headers, and empty header col_N") {
    const std::string html =
        "<table><thead><tr><th>A</th><th>A</th><th></th></tr></thead>"
        "<tbody><tr><td colspan='2'>x</td><td>y</td></tr></tbody></table>";
    const auto res = parser.parse("s = Scraper().select('table').table('rows')")
                         .at("s").scrape_from_string(html);
    REQUIRE(res["rows"].is_array());
    REQUIRE(res["rows"].size() == 1);
    const auto &row = res["rows"][0];
    CHECK(row["A"].as<std::string>() == "x");
    CHECK(row["A_2"].as<std::string>().empty());
    CHECK(row["col_2"].as<std::string>() == "y");
  }

  SECTION("dl collapse_single vs no_collapse and duplicate terms") {
    const std::string html = "<dl><dt>Color</dt><dd>Red</dd><dt>Color</dt><dd>Blue</dd></dl>";
    const auto res = parser.parse("s = Scraper().select('dl').dl('specs')")
                         .at("s").scrape_from_string(html);
    REQUIRE(res["specs"].is_object());
    CHECK(res["specs"]["Color"].as<std::string>() == "Red");
    CHECK(res["specs"]["Color_2"].as<std::string>() == "Blue");
  }

  SECTION("forms skip hidden inputs and default method GET") {
    const std::string html =
        "<form action='/submit'><input type='hidden' name='tok' value='secret'>"
        "<input type='text' name='q' value='abc'></form>";
    const auto res = parser.parse("s = Scraper().select('form').forms('f')")
                         .at("s").scrape_from_string(html);
    REQUIRE(res["f"].is_array());
    REQUIRE(res["f"].size() == 1);
    CHECK(res["f"][0]["method"].as<std::string>() == "GET");
    CHECK(res["f"][0]["action"].as<std::string>() == "/submit");
  }

  SECTION("parse_date unix, unix_ms, relative, unknown TZ throws, unparseable dropped") {
    const auto u = parser.parse("s = Scraper().select('time').text().parse_date(output='unix').set('ts', type='int')")
                       .at("s").scrape_from_string("<time>2026-01-01T00:00:00Z</time>");
    CHECK(u["ts"].as<int64_t>() == 1767225600);

    const auto ums = parser.parse("s = Scraper().select('time').text().parse_date(output='unix_ms').set('ts', type='int')")
                         .at("s").scrape_from_string("<time>2026-01-01T00:00:00Z</time>");
    CHECK(ums["ts"].as<int64_t>() == 1767225600000LL);

    const auto rel = parser.parse("s = Scraper().select('time').text().parse_date().set('d')")
                         .at("s").scrape_from_string("<time>2 hours ago</time>");
    CHECK(rel.contains("d"));

    auto bad_tz = parser.parse("s = Scraper().select('time').text().parse_date(tz='Mars/Olympus').set('d')");
    bad_tz.at("s").set_error_policy(scraper::ErrorPolicy::ThrowOnError);
    CHECK_THROWS_AS(bad_tz.at("s").scrape_from_string("<time>2026-01-01</time>"),
                    std::exception);

    const auto bad = parser.parse("s = Scraper().select('time').text().parse_date().set('d')")
                         .at("s").scrape_from_string("<time>not-a-date</time>");
    CHECK_FALSE(bad.contains("d"));
  }
}

TEST_CASE("MicrodataStep handles multi-token non-SSO itemtype, itemprop, and itemref",
          "[steps][microdata][tdd]") {
  // All attribute values exceed 15 bytes (SSO threshold) to guarantee heap
  // allocation and catch any dangling string_view into temporary std::string.
  const std::string html = R"(
    <html>
      <body>
        <div itemscope
             itemtype="https://schema.org/Product https://schema.org/IndividualProduct"
             itemref="external_manufacturer_ref external_description_ref">
          <span itemprop="product_full_name alternative_product_title">Widget Pro</span>
        </div>
        <div id="external_manufacturer_ref">
          <span itemprop="manufacturer_organization_name">Acme Corp</span>
        </div>
        <div id="external_description_ref">
          <span itemprop="detailed_product_description">High quality widget</span>
        </div>
      </body>
    </html>
  )";

  Document doc;
  doc.parseMemory(html);
  auto body = *doc.Find("body")[0];

  std::vector<std::string> vals;
  jsoncons::json dict = jsoncons::json::object();
  scraper::MicrodataStep("md", false, "", {}, "").apply(body, vals, dict);

  REQUIRE(dict["md"].is_array());
  REQUIRE(dict["md"].size() == 1);
  const auto &item = dict["md"][0];

  REQUIRE(item["@type"].is_array());
  REQUIRE(item["@type"].size() == 2);
  CHECK(item["@type"][0].as<std::string>() == "https://schema.org/Product");
  CHECK(item["@type"][1].as<std::string>() ==
        "https://schema.org/IndividualProduct");

  CHECK(item["product_full_name"].as<std::string>() == "Widget Pro");
  CHECK(item["alternative_product_title"].as<std::string>() == "Widget Pro");
  CHECK(item["manufacturer_organization_name"].as<std::string>() ==
        "Acme Corp");
  CHECK(item["detailed_product_description"].as<std::string>() ==
        "High quality widget");
}
