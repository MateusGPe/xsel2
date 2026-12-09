#include "common/number_parse.hpp"
#include "common/string_utils.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/container/flat_hash_map.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <cctype>
#include <charconv>
#include <vector>

namespace scraper {

using namespace xml_helpers;
using xml_helpers::add_or_append_json;
using xml_helpers::push_element_children_reverse;
using xml_helpers::split_ws_tokens;
using xsel::common::trim_ws;

namespace {
std::vector<std::string> split_ws(std::string_view s) {
  const auto views = split_ws_tokens(s);
  std::vector<std::string> out;
  out.reserve(views.size());
  for (std::string_view v : views) {
    out.emplace_back(v);
  }
  return out;
}
} // namespace

namespace metadata_detail {

namespace {

void push_str_or_array(jsoncons::json &obj, std::string_view key,
                       std::string val, bool always_array = false) {
  if (val.empty()) {
    return;
  }
  add_or_append_json(obj, key, jsoncons::json(std::move(val)), always_array);
}

std::optional<int> parse_int_strict(std::string_view s) {
  if (s.empty()) {
    return std::nullopt;
  }
  int v = 0;
  const char *begin = s.data();
  const char *end = begin + s.size();
  auto [ptr, ec] = std::from_chars(begin, end, v);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return v;
}

std::optional<std::pair<double, double>> parse_lat_lon(std::string_view raw,
                                                       char sep) {
  size_t pos = raw.find(sep);
  if (pos == std::string_view::npos) {
    return std::nullopt;
  }
  const std::string_view s1 = xsel::common::trim_ws_sv(raw.substr(0, pos));
  const std::string_view s2 = xsel::common::trim_ws_sv(raw.substr(pos + 1));
  double lat = 0.0;
  double lon = 0.0;
  if (!s1.empty() && !s2.empty() && xsel::common::parse_double(s1, lat) &&
      xsel::common::parse_double(s2, lon)) {
    return std::make_pair(lat, lon);
  }
  return std::nullopt;
}

jsoncons::json parse_robots_directives(std::string_view content) {
  jsoncons::json dirs = jsoncons::json::object();
  size_t pos = 0;
  while (pos <= content.size()) {
    size_t comma = content.find(',', pos);
    std::string tok = trim_ws(comma == std::string_view::npos
                                  ? content.substr(pos)
                                  : content.substr(pos, comma - pos));
    if (!tok.empty()) {
      std::string lower = absl::AsciiStrToLower(tok);
      size_t colon = lower.find(':');
      if (colon == std::string_view::npos) {
        dirs.insert_or_assign(lower, true);
      } else {
        std::string dk = trim_ws(lower.substr(0, colon));
        std::string dv = trim_ws(lower.substr(colon + 1));
        for (char &c : dk) {
          if (c == '-') {
            c = '_';
          }
        }
        if (auto iv = parse_int_strict(dv)) {
          dirs.insert_or_assign(dk, *iv);
        } else {
          dirs.insert_or_assign(dk, dv);
        }
      }
    }
    if (comma == std::string_view::npos) {
      break;
    }
    pos = comma + 1;
  }
  return dirs;
}

// uses xml_helpers::maybe_resolve_url

void classify_link_into_obj(jsoncons::json &links_obj,
                            const jsoncons::json &link_item) {
  std::string href =
      link_item.contains("href") ? link_item["href"].as_string() : "";
  if (href.empty()) {
    return;
  }
  std::string type = link_item.contains("type")
                         ? absl::AsciiStrToLower(link_item["type"].as_string())
                         : "";
  std::string title =
      link_item.contains("title") ? link_item["title"].as_string() : "";

  if (!link_item.contains("rels") || !link_item["rels"].is_array()) {
    return;
  }
  for (const auto &rv : link_item["rels"].array_range()) {
    if (!rv.is_string()) {
      continue;
    }
    std::string r = rv.as_string();
    if (r == "canonical" && !links_obj.contains("canonical")) {
      links_obj.insert_or_assign("canonical", href);
    } else if (r == "manifest" && !links_obj.contains("manifest")) {
      links_obj.insert_or_assign("manifest", href);
    } else if (r == "webmention" && !links_obj.contains("webmention")) {
      links_obj.insert_or_assign("webmention", href);
    } else if (r == "monetization") {
      if (!links_obj.contains("monetization")) {
        links_obj.insert_or_assign("monetization", jsoncons::json::array());
      }
      links_obj["monetization"].push_back(href);
    } else if (r == "search" &&
               type == "application/opensearchdescription+xml") {
      if (!links_obj.contains("opensearch")) {
        links_obj.insert_or_assign("opensearch", jsoncons::json::array());
      }
      jsoncons::json os = jsoncons::json::object();
      os.insert_or_assign("href", href);
      set_if_non_empty(os, "title", title);
      links_obj["opensearch"].push_back(std::move(os));
    } else if (r == "alternate") {
      if (type == "application/rss+xml" || type == "application/atom+xml" ||
          type == "application/feed+json") {
        if (!links_obj.contains("feeds")) {
          links_obj.insert_or_assign("feeds", jsoncons::json::array());
        }
        jsoncons::json f = jsoncons::json::object();
        f.insert_or_assign("href", href);
        f.insert_or_assign("type", type);
        set_if_non_empty(f, "title", title);
        links_obj["feeds"].push_back(std::move(f));
      } else if (type == "application/json+oembed" ||
                 type == "text/xml+oembed") {
        if (!links_obj.contains("oembed")) {
          links_obj.insert_or_assign("oembed", jsoncons::json::array());
        }
        jsoncons::json oe = jsoncons::json::object();
        oe.insert_or_assign("href", href);
        oe.insert_or_assign("type", type);
        set_if_non_empty(oe, "title", title);
        links_obj["oembed"].push_back(std::move(oe));
      }
    }
  }
}

} // namespace

jsoncons::json build_link_discovery(lxq::NativeNodePtr root,
                                    std::string_view base_url) {
  jsoncons::json rels = jsoncons::json::object();
  jsoncons::json rel_urls = jsoncons::json::object();
  jsoncons::json discovery = jsoncons::json::object();

  std::vector<lxq::NativeNodePtr> stack{root};
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_element(cur) &&
        (tag_equals_ci(cur, "link") || tag_equals_ci(cur, "a")) &&
        has_attr(cur, "rel") && has_attr(cur, "href")) {
      std::string href = trim_ws(get_attr_str(cur, "href"));
      if (!href.empty()) {
        std::string resolved = resolve_url_against(href, base_url);
        auto toks = split_ws(get_attr_str(cur, "rel"));
        if (!toks.empty()) {
          jsoncons::json url_info = rel_urls.contains(resolved)
                                        ? rel_urls[resolved]
                                        : jsoncons::json::object();
          jsoncons::json url_rels =
              (url_info.contains("rels") && url_info["rels"].is_array())
                  ? url_info["rels"]
                  : jsoncons::json::array();
          for (const auto &tok : toks) {
            std::string lt = absl::AsciiStrToLower(tok);
            if (!rels.contains(lt)) {
              rels.insert_or_assign(lt, jsoncons::json::array());
            }
            bool seen = false;
            for (const auto &ex : rels[lt].array_range()) {
              if (ex.is_string() && ex.as_string() == resolved) {
                seen = true;
                break;
              }
            }
            if (!seen) {
              rels[lt].push_back(resolved);
            }
            bool seen_u = false;
            for (const auto &ex : url_rels.array_range()) {
              if (ex.is_string() && ex.as_string() == lt) {
                seen_u = true;
                break;
              }
            }
            if (!seen_u) {
              url_rels.push_back(lt);
            }
          }
          url_info.insert_or_assign("rels", std::move(url_rels));
          set_if_non_empty(url_info, "type", trim_ws(get_attr_str(cur, "type")));
          set_if_non_empty(url_info, "hreflang",
                           trim_ws(get_attr_str(cur, "hreflang")));
          set_if_non_empty(url_info, "title",
                           trim_ws(get_attr_str(cur, "title")));
          set_if_non_empty(url_info, "media",
                           trim_ws(get_attr_str(cur, "media")));
          set_if_non_empty(url_info, "sizes",
                           trim_ws(get_attr_str(cur, "sizes")));
          url_info.insert_or_assign("href", resolved);
          classify_link_into_obj(discovery, url_info);
          url_info.erase("href");
          rel_urls.insert_or_assign(resolved, std::move(url_info));
        }
      }
    }
    push_element_children_reverse(cur, stack);
  }

  jsoncons::json out = jsoncons::json::object();
  out.insert_or_assign("rels", std::move(rels));
  out.insert_or_assign("rel-urls", std::move(rel_urls));
  out.insert_or_assign("discovery", std::move(discovery));
  return out;
}

jsoncons::json build_spec_meta(const RawMetaInput &in, bool resolve_urls,
                               std::string_view base_url) {
  jsoncons::json html_obj = jsoncons::json::object();
  jsoncons::json og_obj = jsoncons::json::object();
  jsoncons::json og_images = jsoncons::json::array();
  jsoncons::json og_videos = jsoncons::json::array();
  jsoncons::json og_audios = jsoncons::json::array();
  jsoncons::json og_article = jsoncons::json::object();
  jsoncons::json og_book = jsoncons::json::object();
  jsoncons::json og_profile = jsoncons::json::object();
  jsoncons::json og_music = jsoncons::json::object();
  jsoncons::json og_product = jsoncons::json::object();

  jsoncons::json tw_obj = jsoncons::json::object();
  jsoncons::json tw_app = jsoncons::json::object();
  jsoncons::json dc_obj = jsoncons::json::object();
  jsoncons::json hw_obj = jsoncons::json::object();
  jsoncons::json prism_obj = jsoncons::json::object();
  jsoncons::json eprints_obj = jsoncons::json::object();
  jsoncons::json robots_obj = jsoncons::json::object();
  jsoncons::json geo_obj = jsoncons::json::object();
  jsoncons::json pics_obj = jsoncons::json::object();
  jsoncons::json sec_obj = jsoncons::json::object();
  jsoncons::json other_obj = jsoncons::json::object();

  set_if_non_empty(html_obj, "title", in.title);
  set_if_non_empty(html_obj, "charset", in.charset);
  set_if_non_empty(html_obj, "lang", in.lang);
  set_if_non_empty(html_obj, "dir", in.dir);
  set_if_non_empty(html_obj, "base", in.base_href);

  auto attach_og_media = [&](jsoncons::json &arr, std::string_view sub,
                             std::string val, bool is_url_field) {
    if (sub.empty() || sub == "url") {
      jsoncons::json item = jsoncons::json::object();
      item.insert_or_assign("url", maybe_resolve_url(val, resolve_urls, base_url));
      arr.push_back(std::move(item));
    } else {
      if (arr.empty()) {
        arr.push_back(jsoncons::json::object());
      }
      auto &cur = arr[arr.size() - 1];
      if (sub == "width" || sub == "height") {
        if (auto iv = parse_int_strict(val)) {
          cur.insert_or_assign(sub, *iv);
        } else {
          cur.insert_or_assign(sub, std::move(val));
        }
      } else if (is_url_field) {
        cur.insert_or_assign(sub, maybe_resolve_url(val, resolve_urls, base_url));
      } else {
        cur.insert_or_assign(sub, std::move(val));
      }
    }
  };

  for (const auto &[raw_key, raw_val] : in.meta_tags) {
    std::string k_lower = absl::AsciiStrToLower(raw_key);
    std::string val = raw_val;

    // 1. Open Graph Protocol
    if (absl::StartsWith(k_lower, "og:")) {
      std::string_view sub = std::string_view(k_lower).substr(3);
      if (sub == "image" || absl::StartsWith(sub, "image:")) {
        std::string_view msub = sub.size() > 5 ? sub.substr(6) : std::string_view{};
        attach_og_media(og_images, msub, std::move(val),
                        msub == "secure_url");
      } else if (sub == "video" || absl::StartsWith(sub, "video:")) {
        std::string_view msub = sub.size() > 5 ? sub.substr(6) : std::string_view{};
        attach_og_media(og_videos, msub, std::move(val),
                        msub == "secure_url");
      } else if (sub == "audio" || absl::StartsWith(sub, "audio:")) {
        std::string_view msub = sub.size() > 5 ? sub.substr(6) : std::string_view{};
        attach_og_media(og_audios, msub, std::move(val),
                        msub == "secure_url");
      } else if (sub == "locale:alternate") {
        push_str_or_array(og_obj, "locale_alternate", std::move(val), true);
      } else if (sub == "url") {
        og_obj.insert_or_assign("url", maybe_resolve_url(val, resolve_urls, base_url));
      } else {
        og_obj.insert_or_assign(sub, std::move(val));
      }
    } else if (absl::StartsWith(k_lower, "article:")) {
      std::string_view sub = std::string_view(k_lower).substr(8);
      if (sub == "tag" || sub == "author") {
        push_str_or_array(og_article, sub, std::move(val), true);
      } else {
        og_article.insert_or_assign(sub, std::move(val));
      }
    } else if (absl::StartsWith(k_lower, "book:")) {
      std::string_view sub = std::string_view(k_lower).substr(5);
      push_str_or_array(og_book, sub, std::move(val),
                        sub == "tag" || sub == "author");
    } else if (absl::StartsWith(k_lower, "profile:")) {
      og_profile.insert_or_assign(std::string_view(k_lower).substr(8),
                                  std::move(val));
    } else if (absl::StartsWith(k_lower, "music:")) {
      std::string sub(std::string_view(k_lower).substr(6));
      for (char &c : sub) {
        if (c == ':') {
          c = '_';
        }
      }
      og_music.insert_or_assign(sub, std::move(val));
    } else if (absl::StartsWith(k_lower, "product:")) {
      std::string sub(std::string_view(k_lower).substr(8));
      for (char &c : sub) {
        if (c == ':') {
          c = '_';
        }
      }
      og_product.insert_or_assign(sub, std::move(val));
    }
    // 2. X / Twitter Cards
    else if (absl::StartsWith(k_lower, "twitter:")) {
      std::string_view sub = std::string_view(k_lower).substr(8);
      if (absl::StartsWith(sub, "app:")) {
        std::string_view rest = sub.substr(4);
        size_t colon = rest.find(':');
        if (colon != std::string_view::npos) {
          std::string_view field = rest.substr(0, colon);
          std::string_view platform = rest.substr(colon + 1);
          if (!tw_app.contains(platform)) {
            tw_app.insert_or_assign(platform, jsoncons::json::object());
          }
          tw_app[platform].insert_or_assign(field, std::move(val));
        }
      } else if (sub == "image" || sub == "image:src") {
        tw_obj.insert_or_assign("image",
                                maybe_resolve_url(val, resolve_urls, base_url));
      } else {
        std::string s(sub);
        for (char &c : s) {
          if (c == ':') {
            c = '_';
          }
        }
        tw_obj.insert_or_assign(s, std::move(val));
      }
    }
    // 3. Dublin Core
    else if (absl::StartsWith(k_lower, "dc.") ||
             absl::StartsWith(k_lower, "dcterms.")) {
      size_t dot = k_lower.find('.');
      std::string_view sub = std::string_view(k_lower).substr(dot + 1);
      bool repeatable = (sub == "creator" || sub == "subject" ||
                         sub == "contributor" || sub == "relation");
      push_str_or_array(dc_obj, sub, std::move(val), repeatable);
    }
    // 4. Highwire Press
    else if (absl::StartsWith(k_lower, "citation_")) {
      bool repeatable = (k_lower == "citation_author" ||
                         k_lower == "citation_author_institution" ||
                         k_lower == "citation_author_orcid" ||
                         k_lower == "citation_keywords");
      push_str_or_array(
          hw_obj, k_lower,
          k_lower == "citation_pdf_url" ? maybe_resolve_url(val, resolve_urls, base_url)
                                        : std::move(val),
          repeatable);
    }
    // 5. PRISM (preserve original camelCase suffix after prism.)
    else if (absl::StartsWith(k_lower, "prism.")) {
      std::string_view sub = std::string_view(raw_key).substr(6);
      prism_obj.insert_or_assign(sub, std::move(val));
    }
    // 6. Eprints / BE Press
    else if (absl::StartsWith(k_lower, "eprints.")) {
      std::string_view sub = std::string_view(raw_key).substr(8);
      bool repeatable =
          (sub == "creators_name" || sub == "keywords" || sub == "subjects");
      push_str_or_array(eprints_obj, sub, std::move(val), repeatable);
    } else if (absl::StartsWith(k_lower, "bepress_citation_")) {
      bool repeatable = (k_lower == "bepress_citation_author");
      push_str_or_array(eprints_obj, k_lower, std::move(val), repeatable);
    }
    // 7. Robots & AI Crawler Directives
    else if (k_lower == "robots" || k_lower == "googlebot" ||
             k_lower == "bingbot" || k_lower == "gptbot" ||
             k_lower == "ccbot" || k_lower == "anthropic-ai" ||
             k_lower == "claudebot") {
      robots_obj.insert_or_assign(k_lower, std::move(val));
      if (k_lower == "robots") {
        robots_obj.insert_or_assign("directives",
                                    parse_robots_directives(robots_obj["robots"].as_string()));
      }
    }
    // 8. Geo / ICBM
    else if (k_lower == "geo.position") {
      jsoncons::json pos = jsoncons::json::object();
      pos.insert_or_assign("raw", val);
      if (auto ll = parse_lat_lon(val, ';')) {
        pos.insert_or_assign("lat", ll->first);
        pos.insert_or_assign("lon", ll->second);
      }
      geo_obj.insert_or_assign("position", std::move(pos));
    } else if (k_lower == "icbm") {
      jsoncons::json icbm = jsoncons::json::object();
      icbm.insert_or_assign("raw", val);
      if (auto ll = parse_lat_lon(val, ',')) {
        icbm.insert_or_assign("lat", ll->first);
        icbm.insert_or_assign("lon", ll->second);
      }
      geo_obj.insert_or_assign("icbm", std::move(icbm));
    } else if (absl::StartsWith(k_lower, "geo.")) {
      geo_obj.insert_or_assign(std::string_view(k_lower).substr(4),
                               std::move(val));
    }
    // 9. PICS / RTA
    else if (k_lower == "rating" || k_lower == "pics-label") {
      if (k_lower == "rating") {
        pics_obj.insert_or_assign("rating", val);
        if (absl::StartsWith(val, "RTA-")) {
          pics_obj.insert_or_assign("is_rta", true);
        }
      } else {
        pics_obj.insert_or_assign("pics_label", std::move(val));
      }
    }
    // 10. Security & Privacy
    else if (k_lower == "content-security-policy" ||
             k_lower == "x-frame-options" ||
             k_lower == "permissions-policy" || k_lower == "gpc") {
      std::string sk = k_lower;
      for (char &c : sk) {
        if (c == '-') {
          c = '_';
        }
      }
      sec_obj.insert_or_assign(sk, std::move(val));
    } else if (k_lower == "referrer") {
      html_obj.insert_or_assign("referrer", val);
      sec_obj.insert_or_assign("referrer", std::move(val));
    }
    // 11. WHATWG HTML & MetaExtensions
    else if (k_lower == "description" || k_lower == "keywords" ||
             k_lower == "author" || k_lower == "application-name" ||
             k_lower == "generator" || k_lower == "viewport" ||
             k_lower == "color-scheme" || k_lower == "theme-color" ||
             k_lower == "creator" || k_lower == "publisher" ||
             k_lower == "format-detection") {
      std::string hk = k_lower;
      for (char &c : hk) {
        if (c == '-') {
          c = '_';
        }
      }
      html_obj.insert_or_assign(hk, std::move(val));
    } else {
      other_obj.insert_or_assign(raw_key, std::move(val));
    }
  }

  if (!og_images.empty()) {
    og_obj.insert_or_assign("images", std::move(og_images));
  }
  if (!og_videos.empty()) {
    og_obj.insert_or_assign("videos", std::move(og_videos));
  }
  if (!og_audios.empty()) {
    og_obj.insert_or_assign("audios", std::move(og_audios));
  }
  if (!og_article.empty()) {
    og_obj.insert_or_assign("article", std::move(og_article));
  }
  if (!og_book.empty()) {
    og_obj.insert_or_assign("book", std::move(og_book));
  }
  if (!og_profile.empty()) {
    og_obj.insert_or_assign("profile", std::move(og_profile));
  }
  if (!og_music.empty()) {
    og_obj.insert_or_assign("music", std::move(og_music));
  }
  if (!og_product.empty()) {
    og_obj.insert_or_assign("product", std::move(og_product));
  }
  if (!tw_app.empty()) {
    tw_obj.insert_or_assign("app", std::move(tw_app));
  }

  jsoncons::json links_obj = jsoncons::json::object();
  jsoncons::json rels_map = jsoncons::json::object();
  for (const auto &l : in.links_list.array_range()) {
    classify_link_into_obj(links_obj, l);
    if (l.contains("href") && l.contains("rels") && l["rels"].is_array()) {
      const std::string href = l["href"].as_string();
      for (const auto &rv : l["rels"].array_range()) {
        if (!rv.is_string()) {
          continue;
        }
        const std::string &r = rv.as_string();
        if (!rels_map.contains(r)) {
          rels_map.insert_or_assign(r, jsoncons::json::array());
        }
        rels_map[r].push_back(href);
      }
    }
  }
  if (!rels_map.empty()) {
    links_obj.insert_or_assign("rels", std::move(rels_map));
  }

  jsoncons::json out = jsoncons::json::object();
  if (!html_obj.empty()) {
    out.insert_or_assign("html", std::move(html_obj));
  }
  if (!links_obj.empty()) {
    out.insert_or_assign("links", std::move(links_obj));
  }
  if (!og_obj.empty()) {
    out.insert_or_assign("open_graph", std::move(og_obj));
  }
  if (!tw_obj.empty()) {
    out.insert_or_assign("twitter", std::move(tw_obj));
  }
  if (!dc_obj.empty()) {
    out.insert_or_assign("dublin_core", std::move(dc_obj));
  }
  if (!hw_obj.empty()) {
    out.insert_or_assign("highwire", std::move(hw_obj));
  }
  if (!prism_obj.empty()) {
    out.insert_or_assign("prism", std::move(prism_obj));
  }
  if (!eprints_obj.empty()) {
    out.insert_or_assign("eprints", std::move(eprints_obj));
  }
  if (!robots_obj.empty()) {
    out.insert_or_assign("robots", std::move(robots_obj));
  }
  if (!geo_obj.empty()) {
    out.insert_or_assign("geo", std::move(geo_obj));
  }
  if (!pics_obj.empty()) {
    out.insert_or_assign("pics_rta", std::move(pics_obj));
  }
  if (!sec_obj.empty()) {
    out.insert_or_assign("security", std::move(sec_obj));
  }
  if (!other_obj.empty()) {
    out.insert_or_assign("other", std::move(other_obj));
  }
  if (in.json_ld.is_array() && !in.json_ld.empty()) {
    out.insert_or_assign("json_ld", in.json_ld);
  }
  if (in.json_ld_by_type.is_object() && !in.json_ld_by_type.empty()) {
    out.insert_or_assign("json_ld_by_type", in.json_ld_by_type);
  }
  return out;
}

jsoncons::json spec_meta_to_common(const jsoncons::json &spec) {
  jsoncons::json out = jsoncons::json::object();

  auto get_s = [](const jsoncons::json &obj, std::string_view k) -> std::string {
    if (obj.is_object() && obj.contains(k) && obj[k].is_string()) {
      return obj[k].as_string();
    }
    return {};
  };

  const jsoncons::json empty_obj = jsoncons::json::object();
  const auto &html = spec.contains("html") ? spec["html"] : empty_obj;
  const auto &og = spec.contains("open_graph") ? spec["open_graph"] : empty_obj;
  const auto &tw = spec.contains("twitter") ? spec["twitter"] : empty_obj;
  const auto &links = spec.contains("links") ? spec["links"] : empty_obj;
  const auto &dc = spec.contains("dublin_core") ? spec["dublin_core"] : empty_obj;

  std::string title = get_s(og, "title");
  if (title.empty()) title = get_s(tw, "title");
  if (title.empty()) title = get_s(html, "title");
  if (title.empty()) title = get_s(dc, "title");
  set_if_non_empty(out, "title", title);

  std::string desc = get_s(og, "description");
  if (desc.empty()) desc = get_s(tw, "description");
  if (desc.empty()) desc = get_s(html, "description");
  if (desc.empty()) desc = get_s(dc, "description");
  set_if_non_empty(out, "description", desc);

  std::string canonical = get_s(links, "canonical");
  set_if_non_empty(out, "canonical", canonical);
  std::string url = !canonical.empty() ? canonical : get_s(og, "url");
  set_if_non_empty(out, "url", url);

  std::string image;
  if (og.contains("images") && og["images"].is_array() && !og["images"].empty()) {
    image = get_s(og["images"][0], "url");
  }
  if (image.empty()) image = get_s(tw, "image");
  set_if_non_empty(out, "image", image);

  set_if_non_empty(out, "type", get_s(og, "type"));
  set_if_non_empty(out, "site_name", get_s(og, "site_name"));
  set_if_non_empty(out, "lang", get_s(html, "lang"));
  set_if_non_empty(out, "charset", get_s(html, "charset"));

  std::string author = get_s(html, "author");
  if (author.empty()) author = get_s(tw, "creator");
  set_if_non_empty(out, "author", author);

  std::string kw = get_s(html, "keywords");
  if (!kw.empty()) {
    jsoncons::json kw_arr = jsoncons::json::array();
    size_t pos = 0;
    while (pos <= kw.size()) {
      size_t comma = kw.find(',', pos);
      std::string tok = trim_ws(comma == std::string_view::npos
                                    ? std::string_view(kw).substr(pos)
                                    : std::string_view(kw).substr(pos, comma - pos));
      if (!tok.empty()) {
        kw_arr.push_back(std::move(tok));
      }
      if (comma == std::string_view::npos) break;
      pos = comma + 1;
    }
    if (!kw_arr.empty()) {
      out.insert_or_assign("keywords", std::move(kw_arr));
    }
  }

  if (links.contains("feeds")) out.insert_or_assign("feeds", links["feeds"]);
  if (links.contains("oembed")) out.insert_or_assign("oembed", links["oembed"]);
  if (spec.contains("robots")) out.insert_or_assign("robots", spec["robots"]);
  if (spec.contains("geo")) out.insert_or_assign("geo", spec["geo"]);
  if (spec.contains("json_ld")) out.insert_or_assign("json_ld", spec["json_ld"]);

  return out;
}

} // namespace metadata_detail

FormatMetadataStep::FormatMetadataStep(std::string_view profile,
                                           std::string_view source_key,
                                           std::string_view target_key)
    : profile_(profile.empty() ? "common" : profile),
      source_key_(source_key), target_key_(target_key) {
  const std::string p = absl::AsciiStrToLower(profile_);
  if (p != "spec" && p != "common" && p != "ogp" && p != "dublin_core" &&
      p != "robots" && p != "citation") {
    throw std::invalid_argument(
        "format_metadata: unknown profile '" + profile_ +
        "' (expected 'spec', 'common', 'ogp', 'dublin_core', 'robots', or 'citation')");
  }
}

jsoncons::json FormatMetadataStep::transform(const jsoncons::json &input) const {
  if (!input.is_object()) {
    return input;
  }

  const jsoncons::json *src = &input;
  if (!source_key_.empty() && input.contains(source_key_) &&
      input[source_key_].is_object()) {
    src = &input[source_key_];
  }

  // Build or reuse spec-structured metadata.
  jsoncons::json spec;
  auto is_obj = [&](std::string_view k) {
    return src->contains(k) && (*src)[k].is_object();
  };
  const bool already_spec =
      is_obj("html") || is_obj("open_graph") || is_obj("dublin_core") ||
      is_obj("highwire") || is_obj("robots");
  if (already_spec) {
    spec = *src;
  } else {
    metadata_detail::RawMetaInput raw_in;
    if (src->contains("title") && (*src)["title"].is_string()) {
      raw_in.title = (*src)["title"].as_string();
    }
    if (src->contains("canonical") && (*src)["canonical"].is_string()) {
      jsoncons::json lobj = jsoncons::json::object();
      lobj.insert_or_assign("href", (*src)["canonical"].as_string());
      jsoncons::json rarr = jsoncons::json::array();
      rarr.push_back("canonical");
      lobj.insert_or_assign("rels", std::move(rarr));
      raw_in.links_list.push_back(std::move(lobj));
    }
    if (src->contains("json_ld")) {
      raw_in.json_ld = (*src)["json_ld"];
    }
    if (src->contains("json_ld_by_type")) {
      raw_in.json_ld_by_type = (*src)["json_ld_by_type"];
    }
    for (const auto &kv : src->object_range()) {
      if (kv.key() == "title" || kv.key() == "canonical" ||
          kv.key() == "json_ld" || kv.key() == "json_ld_by_type") {
        continue;
      }
      if (kv.value().is_string()) {
        raw_in.meta_tags.emplace_back(kv.key(), kv.value().as_string());
      } else if (kv.value().is_array()) {
        for (const auto &el : kv.value().array_range()) {
          if (el.is_string()) {
            raw_in.meta_tags.emplace_back(kv.key(), el.as_string());
          }
        }
      }
    }
    spec = metadata_detail::build_spec_meta(raw_in, false, "");
  }

  std::string prof = absl::AsciiStrToLower(profile_);
  jsoncons::json formatted = jsoncons::json::object();

  if (prof == "spec") {
    formatted = std::move(spec);
  } else if (prof == "common") {
    formatted = metadata_detail::spec_meta_to_common(spec);
  } else if (prof == "ogp") {
    if (spec.contains("open_graph")) {
      formatted = spec["open_graph"];
    }
  } else if (prof == "dublin_core") {
    if (spec.contains("dublin_core")) {
      formatted = spec["dublin_core"];
    }
  } else if (prof == "robots") {
    if (spec.contains("robots")) {
      formatted = spec["robots"];
    }
  } else if (prof == "citation") {
    const jsoncons::json empty_obj = jsoncons::json::object();
    const auto &hw = spec.contains("highwire") ? spec["highwire"] : empty_obj;
    const auto &pr = spec.contains("prism") ? spec["prism"] : empty_obj;
    const auto &ep = spec.contains("eprints") ? spec["eprints"] : empty_obj;
    const auto &dc =
        spec.contains("dublin_core") ? spec["dublin_core"] : empty_obj;

    auto first_of = [&](std::initializer_list<std::pair<const jsoncons::json *, std::string_view>> cands) -> std::string {
      for (const auto &[obj, k] : cands) {
        if (obj->is_object() && obj->contains(k)) {
          const auto &v = (*obj)[k];
          if (v.is_string() && !v.as_string().empty()) return v.as_string();
          if (v.is_array() && !v.empty() && v[0].is_string()) return v[0].as_string();
        }
      }
      return {};
    };

    xml_helpers::set_if_non_empty(
        formatted, "title",
        first_of({{&hw, "citation_title"}, {&ep, "title"}, {&ep, "bepress_citation_title"}, {&dc, "title"}}));
    xml_helpers::set_if_non_empty(
        formatted, "journal",
        first_of({{&hw, "citation_journal_title"}, {&pr, "publicationName"}}));
    xml_helpers::set_if_non_empty(
        formatted, "volume",
        first_of({{&hw, "citation_volume"}, {&pr, "volume"}}));
    xml_helpers::set_if_non_empty(
        formatted, "issue",
        first_of({{&hw, "citation_issue"}, {&pr, "number"}}));
    xml_helpers::set_if_non_empty(
        formatted, "first_page",
        first_of({{&hw, "citation_firstpage"}, {&pr, "startingPage"}}));
    xml_helpers::set_if_non_empty(
        formatted, "last_page",
        first_of({{&hw, "citation_lastpage"}, {&pr, "endingPage"}}));
    xml_helpers::set_if_non_empty(
        formatted, "date",
        first_of({{&hw, "citation_publication_date"}, {&pr, "publicationDate"}, {&dc, "issued"}, {&dc, "date"}}));
    xml_helpers::set_if_non_empty(
        formatted, "doi",
        first_of({{&hw, "citation_doi"}, {&pr, "doi"}}));
    xml_helpers::set_if_non_empty(
        formatted, "pmid", first_of({{&hw, "citation_pmid"}}));
    xml_helpers::set_if_non_empty(
        formatted, "arxiv_id", first_of({{&hw, "citation_arxiv_id"}}));
    xml_helpers::set_if_non_empty(
        formatted, "issn",
        first_of({{&hw, "citation_issn"}, {&pr, "issn"}}));
    xml_helpers::set_if_non_empty(
        formatted, "isbn",
        first_of({{&hw, "citation_isbn"}, {&pr, "isbn"}}));
    xml_helpers::set_if_non_empty(
        formatted, "pdf_url", first_of({{&hw, "citation_pdf_url"}}));
    xml_helpers::set_if_non_empty(
        formatted, "abstract", first_of({{&dc, "abstract"}, {&dc, "description"}}));

    if (hw.contains("citation_author")) {
      formatted.insert_or_assign("authors", hw["citation_author"]);
    } else if (ep.contains("creators_name")) {
      formatted.insert_or_assign("authors", ep["creators_name"]);
    } else if (dc.contains("creator")) {
      formatted.insert_or_assign("authors", dc["creator"]);
    }
  } else {
    formatted = std::move(spec);
  }

  if (source_key_.empty() && target_key_.empty()) {
    return formatted;
  }
  jsoncons::json out = input;
  const std::string &dest = target_key_.empty() ? source_key_ : target_key_;
  out.insert_or_assign(dest, std::move(formatted));
  return out;
}

} // namespace scraper
