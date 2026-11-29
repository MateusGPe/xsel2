#include "scraper/steps/metadata_steps.hpp"
#include "common/string_utils.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/container/flat_hash_map.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <cctype>
#include <vector>

namespace scraper {

namespace {

using namespace xml_helpers;
using xsel::common::trim_ws;

std::vector<std::string> split_ws(std::string_view s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
      ++i;
    }
    size_t start = i;
    while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) {
      ++i;
    }
    if (i > start) {
      out.emplace_back(s.substr(start, i - start));
    }
  }
  return out;
}

bool has_class_token_exact(xmlNodePtr el, std::string_view token) {
  for (const auto &cls : split_ws(get_attr_str(el, "class"))) {
    if (cls == token) {
      return true;
    }
  }
  return false;
}

int hex_val(char c) noexcept {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return 10 + (c - 'a');
  }
  if (c >= 'A' && c <= 'F') {
    return 10 + (c - 'A');
  }
  return -1;
}

std::string url_decode_kev(std::string_view in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    char c = in[i];
    if (c == '+') {
      out.push_back(' ');
    } else if (c == '%' && i + 2 < in.size()) {
      int hi = hex_val(in[i + 1]);
      int lo = hex_val(in[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
      } else {
        out.push_back(c);
      }
    } else {
      out.push_back(c);
    }
  }
  return out;
}

void push_kev_value(jsoncons::json &obj, std::string_view key,
                    std::string val, bool force_array = false) {
  if (!obj.contains(key)) {
    if (force_array) {
      jsoncons::json arr = jsoncons::json::array();
      arr.push_back(std::move(val));
      obj.insert_or_assign(key, std::move(arr));
    } else {
      obj.insert_or_assign(key, std::move(val));
    }
  } else if (obj[key].is_array()) {
    obj[key].push_back(std::move(val));
  } else {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(obj[key]));
    arr.push_back(std::move(val));
    obj.insert_or_assign(key, std::move(arr));
  }
}

jsoncons::json parse_coins_spec(std::string_view title) {
  jsoncons::json ctx = jsoncons::json::object();
  jsoncons::json rft = jsoncons::json::object();

  size_t pos = 0;
  while (pos <= title.size()) {
    size_t amp = title.find('&', pos);
    std::string_view pair =
        amp == std::string_view::npos ? title.substr(pos)
                                      : title.substr(pos, amp - pos);
    if (!pair.empty()) {
      size_t eq = pair.find('=');
      std::string key = url_decode_kev(eq == std::string_view::npos
                                           ? pair
                                           : pair.substr(0, eq));
      std::string val = url_decode_kev(eq == std::string_view::npos
                                           ? std::string_view{}
                                           : pair.substr(eq + 1));
      if (!key.empty()) {
        if (absl::StartsWith(key, "rft.")) {
          std::string sub = key.substr(4);
          if (!sub.empty()) {
            push_kev_value(rft, sub, std::move(val), /*force_array=*/(sub == "au"));
          }
        } else if (key == "rft_id") {
          push_kev_value(ctx, key, std::move(val), /*force_array=*/true);
        } else {
          push_kev_value(ctx, key, std::move(val));
        }
      }
    }
    if (amp == std::string_view::npos) {
      break;
    }
    pos = amp + 1;
  }

  if (!rft.empty()) {
    ctx.insert_or_assign("rft", std::move(rft));
  }
  return ctx;
}

std::string first_str(const jsoncons::json &obj, std::string_view key) {
  if (!obj.is_object() || !obj.contains(key)) {
    return {};
  }
  const auto &v = obj[key];
  if (v.is_string()) {
    return v.as_string();
  }
  if (v.is_array() && !v.empty() && v[0].is_string()) {
    return v[0].as_string();
  }
  return {};
}

jsoncons::json coins_spec_to_common(const jsoncons::json &spec) {
  jsoncons::json out = jsoncons::json::object();
  const jsoncons::json empty_obj = jsoncons::json::object();
  const auto &rft =
      (spec.contains("rft") && spec["rft"].is_object()) ? spec["rft"]
                                                        : empty_obj;

  std::string val_fmt = first_str(spec, "rft_val_fmt");
  std::string genre = first_str(rft, "genre");
  std::string type = genre;
  if (type.empty()) {
    if (absl::StrContains(val_fmt, "mtx:journal")) {
      type = "article";
    } else if (absl::StrContains(val_fmt, "mtx:book")) {
      type = "book";
    } else if (absl::StrContains(val_fmt, "mtx:dissertation")) {
      type = "dissertation";
    } else if (absl::StrContains(val_fmt, "mtx:patent")) {
      type = "patent";
    }
  }
  set_if_non_empty(out, "type", type);

  std::string title = first_str(rft, "atitle");
  if (title.empty()) {
    title = first_str(rft, "btitle");
  }
  if (title.empty()) {
    title = first_str(rft, "title");
  }
  set_if_non_empty(out, "title", title);

  std::string container = first_str(rft, "jtitle");
  if (container.empty()) {
    container = first_str(rft, "stitle");
  }
  if (container.empty() && !first_str(rft, "atitle").empty()) {
    container = first_str(rft, "btitle");
  }
  set_if_non_empty(out, "container_title", container);

  jsoncons::json authors = jsoncons::json::array();
  if (rft.contains("au")) {
    const auto &au = rft["au"];
    if (au.is_array()) {
      for (const auto &a : au.array_range()) {
        if (a.is_string() && !a.as_string().empty()) {
          authors.push_back(a.as_string());
        }
      }
    } else if (au.is_string() && !au.as_string().empty()) {
      authors.push_back(au.as_string());
    }
  } else {
    std::string last = first_str(rft, "aulast");
    std::string first = first_str(rft, "aufirst");
    if (!last.empty() && !first.empty()) {
      authors.push_back(last + ", " + first);
    } else if (!last.empty()) {
      authors.push_back(last);
    }
  }
  if (!authors.empty()) {
    out.insert_or_assign("authors", std::move(authors));
  }

  set_if_non_empty(out, "date", first_str(rft, "date"));
  set_if_non_empty(out, "volume", first_str(rft, "volume"));
  set_if_non_empty(out, "issue", first_str(rft, "issue"));

  std::string spage = first_str(rft, "spage");
  std::string epage = first_str(rft, "epage");
  std::string pages = first_str(rft, "pages");
  if (pages.empty() && !spage.empty()) {
    pages = epage.empty() ? spage : (spage + "-" + epage);
  }
  set_if_non_empty(out, "pages", pages);

  set_if_non_empty(out, "issn", first_str(rft, "issn"));
  set_if_non_empty(out, "isbn", first_str(rft, "isbn"));

  if (spec.contains("rft_id") && spec["rft_id"].is_array()) {
    jsoncons::json ids = jsoncons::json::array();
    std::string doi;
    for (const auto &idv : spec["rft_id"].array_range()) {
      if (!idv.is_string()) {
        continue;
      }
      const std::string &s = idv.as_string();
      ids.push_back(s);
      if (doi.empty() && absl::StartsWith(s, "info:doi/")) {
        doi = s.substr(9);
      }
    }
    set_if_non_empty(out, "doi", doi);
    if (!ids.empty()) {
      out.insert_or_assign("identifiers", std::move(ids));
    }
  }

  return out;
}

} // namespace

void CoinsStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  jsoncons::json result = jsoncons::json::array();
  std::vector<xmlNodePtr> stack{node.getRaw()};
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (cur->type == XML_ELEMENT_NODE && tag_equals_ci(cur, "span") &&
        has_class_token_exact(cur, "Z3988") && has_attr(cur, "title")) {
      std::string title = trim_ws(get_attr_str(cur, "title"));
      if (!title.empty()) {
        jsoncons::json spec = parse_coins_spec(title);
        if (absl::EqualsIgnoreCase(format_, "common")) {
          result.push_back(coins_spec_to_common(spec));
        } else {
          result.push_back(std::move(spec));
        }
      }
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }

  store_step_json(key_, std::move(result), opts_, values, dict);
}

namespace {

constexpr int kMaxMf2Depth = 64;

bool is_mf2_prefix(std::string_view cls, std::string_view prefix) {
  return cls.size() > prefix.size() && absl::StartsWith(cls, prefix);
}

std::string serialize_inner_html(xmlNodePtr el) {
  if (!el) {
    return {};
  }
  std::string out;
  for (xmlNodePtr c = el->children; c != nullptr; c = c->next) {
    xmlBufferPtr buf = xmlBufferCreate();
    if (!buf) {
      continue;
    }
    int len = xmlNodeDump(buf, el->doc, c, 0, 0);
    if (len > 0 && xmlBufferContent(buf)) {
      out.append(reinterpret_cast<const char *>(xmlBufferContent(buf)),
                 static_cast<size_t>(len));
    }
    xmlBufferFree(buf);
  }
  return trim_ws(out);
}

std::string normalize_ws_text(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  bool in_ws = true;
  for (unsigned char c : s) {
    if (std::isspace(c)) {
      if (!in_ws) {
        out.push_back(' ');
        in_ws = true;
      }
    } else {
      out.push_back(static_cast<char>(c));
      in_ws = false;
    }
  }
  if (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

std::optional<std::string> extract_value_class_pattern(xmlNodePtr el) {
  std::string acc;
  bool found = false;
  std::vector<xmlNodePtr> stack;
  for (xmlNodePtr c = el->last; c != nullptr; c = c->prev) {
    if (c->type == XML_ELEMENT_NODE) {
      stack.push_back(c);
    }
  }
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    auto classes = split_ws(get_attr_str(cur, "class"));
    bool is_val_title = false;
    bool is_val = false;
    for (const auto &c : classes) {
      if (c == "value-title") {
        is_val_title = true;
      } else if (c == "value") {
        is_val = true;
      }
    }
    if (is_val_title && has_attr(cur, "title")) {
      acc += trim_ws(get_attr_str(cur, "title"));
      found = true;
      continue;
    }
    if (is_val) {
      if (tag_equals_ci(cur, "img") || tag_equals_ci(cur, "area")) {
        acc += trim_ws(get_attr_str(cur, "alt"));
      } else if (tag_equals_ci(cur, "data") && has_attr(cur, "value")) {
        acc += trim_ws(get_attr_str(cur, "value"));
      } else if (tag_equals_ci(cur, "abbr") && has_attr(cur, "title")) {
        acc += trim_ws(get_attr_str(cur, "title"));
      } else if (tag_equals_ci(cur, "time") && has_attr(cur, "datetime")) {
        acc += trim_ws(get_attr_str(cur, "datetime"));
      } else {
        acc += trim_ws(xml_char_to_string(xmlNodeGetContent(cur)));
      }
      found = true;
      continue;
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }
  if (!found) {
    return std::nullopt;
  }
  return acc;
}

std::string extract_mf2_p_value(xmlNodePtr el) {
  if (auto vcp = extract_value_class_pattern(el)) {
    return *vcp;
  }
  if ((tag_equals_ci(el, "abbr") || tag_equals_ci(el, "link")) &&
      has_attr(el, "title")) {
    return trim_ws(get_attr_str(el, "title"));
  }
  if ((tag_equals_ci(el, "data") || tag_equals_ci(el, "input")) &&
      has_attr(el, "value")) {
    return trim_ws(get_attr_str(el, "value"));
  }
  if ((tag_equals_ci(el, "img") || tag_equals_ci(el, "area")) &&
      has_attr(el, "alt")) {
    return trim_ws(get_attr_str(el, "alt"));
  }
  return normalize_ws_text(xml_char_to_string(xmlNodeGetContent(el)));
}

std::string extract_mf2_u_value(xmlNodePtr el, std::string_view base_url) {
  std::string raw;
  if ((tag_equals_ci(el, "a") || tag_equals_ci(el, "area") ||
       tag_equals_ci(el, "link")) &&
      has_attr(el, "href")) {
    raw = trim_ws(get_attr_str(el, "href"));
  } else if ((tag_equals_ci(el, "img") || tag_equals_ci(el, "audio") ||
              tag_equals_ci(el, "video") || tag_equals_ci(el, "source")) &&
             has_attr(el, "src")) {
    raw = trim_ws(get_attr_str(el, "src"));
  } else if (tag_equals_ci(el, "object") && has_attr(el, "data")) {
    raw = trim_ws(get_attr_str(el, "data"));
  } else if (tag_equals_ci(el, "video") && has_attr(el, "poster")) {
    raw = trim_ws(get_attr_str(el, "poster"));
  } else if (auto vcp = extract_value_class_pattern(el)) {
    raw = *vcp;
  } else if (tag_equals_ci(el, "abbr") && has_attr(el, "title")) {
    raw = trim_ws(get_attr_str(el, "title"));
  } else if ((tag_equals_ci(el, "data") || tag_equals_ci(el, "input")) &&
             has_attr(el, "value")) {
    raw = trim_ws(get_attr_str(el, "value"));
  } else {
    raw = normalize_ws_text(xml_char_to_string(xmlNodeGetContent(el)));
  }
  if (raw.empty()) {
    return {};
  }
  return resolve_url_against(raw, base_url);
}

std::string extract_mf2_dt_value(xmlNodePtr el) {
  if (auto vcp = extract_value_class_pattern(el)) {
    return *vcp;
  }
  if ((tag_equals_ci(el, "time") || tag_equals_ci(el, "ins") ||
       tag_equals_ci(el, "del")) &&
      has_attr(el, "datetime")) {
    return trim_ws(get_attr_str(el, "datetime"));
  }
  if (tag_equals_ci(el, "abbr") && has_attr(el, "title")) {
    return trim_ws(get_attr_str(el, "title"));
  }
  if ((tag_equals_ci(el, "data") || tag_equals_ci(el, "input")) &&
      has_attr(el, "value")) {
    return trim_ws(get_attr_str(el, "value"));
  }
  return normalize_ws_text(xml_char_to_string(xmlNodeGetContent(el)));
}

void add_mf2_prop(jsoncons::json &props, std::string_view name,
                  jsoncons::json val) {
  if (!props.contains(name) || !props[name].is_array()) {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(val));
    props.insert_or_assign(name, std::move(arr));
  } else {
    props[name].push_back(std::move(val));
  }
}

jsoncons::json parse_mf2_item(xmlNodePtr root,
                              const std::vector<std::string> &root_types,
                              std::string_view base_url, int depth) {
  jsoncons::json item = jsoncons::json::object();
  jsoncons::json type_arr = jsoncons::json::array();
  for (const auto &t : root_types) {
    type_arr.push_back(t);
  }
  item.insert_or_assign("type", std::move(type_arr));

  jsoncons::json props = jsoncons::json::object();
  jsoncons::json children = jsoncons::json::array();

  if (depth < kMaxMf2Depth) {
    auto walk = [&](auto &self, xmlNodePtr el) -> void {
      for (xmlNodePtr c = el->children; c != nullptr; c = c->next) {
        if (c->type != XML_ELEMENT_NODE) {
          continue;
        }
        auto classes = split_ws(get_attr_str(c, "class"));
        std::vector<std::string> child_h_types;
        std::vector<std::pair<char, std::string>> prop_specs;
        for (const auto &cls : classes) {
          if (is_mf2_prefix(cls, "h-")) {
            child_h_types.push_back(cls);
          } else if (is_mf2_prefix(cls, "p-")) {
            prop_specs.emplace_back('p', cls.substr(2));
          } else if (is_mf2_prefix(cls, "u-")) {
            prop_specs.emplace_back('u', cls.substr(2));
          } else if (is_mf2_prefix(cls, "dt-")) {
            prop_specs.emplace_back('d', cls.substr(3));
          } else if (is_mf2_prefix(cls, "e-")) {
            prop_specs.emplace_back('e', cls.substr(2));
          }
        }

        if (!child_h_types.empty()) {
          jsoncons::json nested =
              parse_mf2_item(c, child_h_types, base_url, depth + 1);
          if (prop_specs.empty()) {
            children.push_back(std::move(nested));
          } else {
            for (const auto &[kind, pname] : prop_specs) {
              (void)kind;
              add_mf2_prop(props, pname, nested);
            }
          }
          continue;
        }

        for (const auto &[kind, pname] : prop_specs) {
          if (kind == 'p') {
            add_mf2_prop(props, pname, jsoncons::json(extract_mf2_p_value(c)));
          } else if (kind == 'u') {
            std::string u = extract_mf2_u_value(c, base_url);
            if (!u.empty()) {
              add_mf2_prop(props, pname, jsoncons::json(std::move(u)));
            }
          } else if (kind == 'd') {
            add_mf2_prop(props, pname, jsoncons::json(extract_mf2_dt_value(c)));
          } else if (kind == 'e') {
            jsoncons::json eobj = jsoncons::json::object();
            eobj.insert_or_assign("html", serialize_inner_html(c));
            eobj.insert_or_assign(
                "value",
                normalize_ws_text(xml_char_to_string(xmlNodeGetContent(c))));
            add_mf2_prop(props, pname, std::move(eobj));
          }
        }

        self(self, c);
      }
    };
    walk(walk, root);
  }

  item.insert_or_assign("properties", std::move(props));
  if (!children.empty()) {
    item.insert_or_assign("children", std::move(children));
  }
  return item;
}

jsoncons::json mf2_item_to_common(const jsoncons::json &item) {
  jsoncons::json out = jsoncons::json::object();
  if (item.contains("type") && item["type"].is_array()) {
    const auto &t = item["type"];
    if (t.size() == 1) {
      out.insert_or_assign("type", t[0]);
    } else if (!t.empty()) {
      out.insert_or_assign("type", t);
    }
  }
  if (item.contains("properties") && item["properties"].is_object()) {
    for (const auto &kv : item["properties"].object_range()) {
      const auto &arr = kv.value();
      if (!arr.is_array() || arr.empty()) {
        continue;
      }
      auto conv = [](const jsoncons::json &v) -> jsoncons::json {
        if (v.is_object() && v.contains("type") && v.contains("properties")) {
          return mf2_item_to_common(v);
        }
        return v;
      };
      if (arr.size() == 1) {
        out.insert_or_assign(kv.key(), conv(arr[0]));
      } else {
        jsoncons::json out_arr = jsoncons::json::array();
        for (const auto &el : arr.array_range()) {
          out_arr.push_back(conv(el));
        }
        out.insert_or_assign(kv.key(), std::move(out_arr));
      }
    }
  }
  if (item.contains("children") && item["children"].is_array() &&
      !item["children"].empty()) {
    jsoncons::json ch = jsoncons::json::array();
    for (const auto &c : item["children"].array_range()) {
      ch.push_back(mf2_item_to_common(c));
    }
    out.insert_or_assign("children", std::move(ch));
  }
  return out;
}

} // namespace

void MicroformatsStep::apply(Node node, std::vector<std::string> &values,
                             jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  jsoncons::json items = jsoncons::json::array();
  jsoncons::json rels = jsoncons::json::object();
  jsoncons::json rel_urls = jsoncons::json::object();

  auto collect_rels = [&](xmlNodePtr el) {
    if (!(tag_equals_ci(el, "a") || tag_equals_ci(el, "link") ||
          tag_equals_ci(el, "area")) ||
        !has_attr(el, "rel") || !has_attr(el, "href")) {
      return;
    }
    std::string href = trim_ws(get_attr_str(el, "href"));
    if (href.empty()) {
      return;
    }
    std::string resolved = resolve_url_against(href, base_url_);
    auto rel_tokens = split_ws(get_attr_str(el, "rel"));
    if (rel_tokens.empty()) {
      return;
    }
    jsoncons::json url_info = rel_urls.contains(resolved)
                                  ? rel_urls[resolved]
                                  : jsoncons::json::object();
    jsoncons::json url_rels =
        (url_info.contains("rels") && url_info["rels"].is_array())
            ? url_info["rels"]
            : jsoncons::json::array();

    for (auto &tok : rel_tokens) {
      std::string lower_tok = absl::AsciiStrToLower(tok);
      if (!rels.contains(lower_tok)) {
        rels.insert_or_assign(lower_tok, jsoncons::json::array());
      }
      bool seen_in_rel = false;
      for (const auto &existing : rels[lower_tok].array_range()) {
        if (existing.is_string() && existing.as_string() == resolved) {
          seen_in_rel = true;
          break;
        }
      }
      if (!seen_in_rel) {
        rels[lower_tok].push_back(resolved);
      }

      bool seen_in_url = false;
      for (const auto &existing : url_rels.array_range()) {
        if (existing.is_string() && existing.as_string() == lower_tok) {
          seen_in_url = true;
          break;
        }
      }
      if (!seen_in_url) {
        url_rels.push_back(lower_tok);
      }
    }
    url_info.insert_or_assign("rels", std::move(url_rels));
    set_if_non_empty(url_info, "type", trim_ws(get_attr_str(el, "type")));
    set_if_non_empty(url_info, "hreflang",
                     trim_ws(get_attr_str(el, "hreflang")));
    set_if_non_empty(url_info, "title", trim_ws(get_attr_str(el, "title")));
    set_if_non_empty(url_info, "media", trim_ws(get_attr_str(el, "media")));
    rel_urls.insert_or_assign(resolved, std::move(url_info));
  };

  auto walk_top = [&](auto &self, xmlNodePtr el) -> void {
    if (!el || el->type != XML_ELEMENT_NODE) {
      return;
    }
    collect_rels(el);
    auto classes = split_ws(get_attr_str(el, "class"));
    std::vector<std::string> h_types;
    for (const auto &cls : classes) {
      if (is_mf2_prefix(cls, "h-")) {
        h_types.push_back(cls);
      }
    }
    if (!h_types.empty()) {
      items.push_back(parse_mf2_item(el, h_types, base_url_, 0));
      // Still collect rels inside this item's subtree.
      std::vector<xmlNodePtr> stack{el};
      while (!stack.empty()) {
        xmlNodePtr cur = stack.back();
        stack.pop_back();
        if (cur != el) {
          collect_rels(cur);
        }
        for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
          if (c->type == XML_ELEMENT_NODE) {
            stack.push_back(c);
          }
        }
      }
      return;
    }
    for (xmlNodePtr c = el->children; c != nullptr; c = c->next) {
      if (c->type == XML_ELEMENT_NODE) {
        self(self, c);
      }
    }
  };

  walk_top(walk_top, node.getRaw());

  if (absl::EqualsIgnoreCase(format_, "common")) {
    jsoncons::json common_items = jsoncons::json::array();
    for (const auto &it : items.array_range()) {
      common_items.push_back(mf2_item_to_common(it));
    }
    items = std::move(common_items);
  }

  jsoncons::json result = jsoncons::json::object();
  result.insert_or_assign("items", std::move(items));
  result.insert_or_assign("rels", std::move(rels));
  result.insert_or_assign("rel-urls", std::move(rel_urls));
  store_step_json(key_, std::move(result), opts_, values, dict);
}

namespace {

using PrefixMap = absl::flat_hash_map<std::string, std::string>;

PrefixMap default_rdfa_prefixes() {
  return {
      {"schema", "http://schema.org/"},
      {"og", "http://ogp.me/ns#"},
      {"dc", "http://purl.org/dc/terms/"},
      {"dcterms", "http://purl.org/dc/terms/"},
      {"foaf", "http://xmlns.com/foaf/0.1/"},
      {"xsd", "http://www.w3.org/2001/XMLSchema#"},
      {"rdf", "http://www.w3.org/1999/02/22-rdf-syntax-ns#"},
      {"rdfs", "http://www.w3.org/2000/01/rdf-schema#"},
      {"owl", "http://www.w3.org/2002/07/owl#"},
      {"skos", "http://www.w3.org/2004/02/skos/core#"},
      {"cc", "http://creativecommons.org/ns#"},
      {"vcard", "http://www.w3.org/2006/vcard/ns#"},
      {"sioc", "http://rdfs.org/sioc/ns#"},
  };
}

void parse_rdfa_prefixes(std::string_view raw, PrefixMap &prefixes) {
  auto tokens = split_ws(raw);
  for (size_t i = 0; i + 1 < tokens.size(); i += 2) {
    std::string p = tokens[i];
    if (!p.empty() && p.back() == ':') {
      p.pop_back();
      prefixes[p] = tokens[i + 1];
    }
  }
}

std::string expand_rdfa_term(std::string_view term, std::string_view vocab,
                             const PrefixMap &prefixes) {
  if (term.empty()) {
    return {};
  }
  if (absl::StartsWith(term, "http://") ||
      absl::StartsWith(term, "https://") || absl::StartsWith(term, "urn:") ||
      absl::StartsWith(term, "_:")) {
    return std::string(term);
  }
  size_t colon = term.find(':');
  if (colon != std::string_view::npos) {
    std::string prefix(term.substr(0, colon));
    std::string_view local = term.substr(colon + 1);
    if (auto it = prefixes.find(prefix); it != prefixes.end()) {
      return it->second + std::string(local);
    }
    return std::string(term);
  }
  if (!vocab.empty()) {
    return std::string(vocab) + std::string(term);
  }
  return std::string(term);
}

std::string short_rdfa_name(std::string_view iri) {
  size_t hash = iri.rfind('#');
  size_t slash = iri.rfind('/');
  size_t pos = std::string_view::npos;
  if (hash != std::string_view::npos && slash != std::string_view::npos) {
    pos = std::max(hash, slash);
  } else if (hash != std::string_view::npos) {
    pos = hash;
  } else {
    pos = slash;
  }
  if (pos != std::string_view::npos && pos + 1 < iri.size()) {
    return std::string(iri.substr(pos + 1));
  }
  return std::string(iri);
}

void add_rdfa_prop(jsoncons::json &obj, std::string_view key,
                   jsoncons::json val) {
  if (!obj.contains(key)) {
    obj.insert_or_assign(key, std::move(val));
  } else if (obj[key].is_array()) {
    obj[key].push_back(std::move(val));
  } else {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(obj[key]));
    arr.push_back(std::move(val));
    obj.insert_or_assign(key, std::move(arr));
  }
}

std::string maybe_resolve_rdfa(std::string_view val, bool resolve_urls,
                               std::string_view base_url) {
  if (!resolve_urls || base_url.empty() || val.empty()) {
    return std::string(val);
  }
  return resolve_url_against(val, base_url);
}

jsoncons::json rdfa_node_to_common(const jsoncons::json &node) {
  if (node.is_object()) {
    if (node.contains("@value") && node.size() <= 2) {
      return node["@value"];
    }
    jsoncons::json out = jsoncons::json::object();
    for (const auto &kv : node.object_range()) {
      std::string k = kv.key();
      if (k == "@id") {
        out.insert_or_assign("id", kv.value());
      } else if (k == "@reverse") {
        out.insert_or_assign("reverse", rdfa_node_to_common(kv.value()));
      } else if (k == "@type") {
        if (kv.value().is_string()) {
          out.insert_or_assign("type", short_rdfa_name(kv.value().as_string()));
        } else if (kv.value().is_array()) {
          jsoncons::json arr = jsoncons::json::array();
          for (const auto &t : kv.value().array_range()) {
            arr.push_back(t.is_string() ? jsoncons::json(short_rdfa_name(t.as_string()))
                                        : t);
          }
          out.insert_or_assign("type", std::move(arr));
        }
      } else {
        std::string short_k = short_rdfa_name(k);
        if (kv.value().is_array()) {
          jsoncons::json arr = jsoncons::json::array();
          for (const auto &el : kv.value().array_range()) {
            arr.push_back(rdfa_node_to_common(el));
          }
          out.insert_or_assign(short_k, std::move(arr));
        } else {
          out.insert_or_assign(short_k, rdfa_node_to_common(kv.value()));
        }
      }
    }
    return out;
  }
  return node;
}

} // namespace

void RdfaStep::apply(Node node, std::vector<std::string> &values,
                     jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  jsoncons::json items = jsoncons::json::array();
  int blank_counter = 0;

  auto walk_rdfa = [&](auto &self, xmlNodePtr el, std::string vocab,
                       PrefixMap prefixes, jsoncons::json *current_subj,
                       int depth) -> void {
    if (!el || el->type != XML_ELEMENT_NODE || depth > kMaxMf2Depth) {
      return;
    }

    if (has_attr(el, "vocab")) {
      vocab = trim_ws(get_attr_str(el, "vocab"));
    }
    if (has_attr(el, "prefix")) {
      parse_rdfa_prefixes(get_attr_str(el, "prefix"), prefixes);
    }

    bool has_typeof = has_attr(el, "typeof");
    bool has_about = has_attr(el, "about");
    bool has_resource = has_attr(el, "resource");
    bool has_prop = has_attr(el, "property");
    bool has_rel = has_attr(el, "rel");
    bool has_rev = has_attr(el, "rev");

    auto extract_literal_val = [&](xmlNodePtr target) -> jsoncons::json {
      std::string raw;
      if (has_attr(target, "content")) {
        raw = trim_ws(get_attr_str(target, "content"));
      } else if (tag_equals_ci(target, "time") && has_attr(target, "datetime")) {
        raw = trim_ws(get_attr_str(target, "datetime"));
      } else if ((tag_equals_ci(target, "a") || tag_equals_ci(target, "link") ||
                  tag_equals_ci(target, "area")) &&
                 has_attr(target, "href") && !has_typeof) {
        raw = maybe_resolve_rdfa(trim_ws(get_attr_str(target, "href")),
                                 resolve_urls_, base_url_);
      } else if ((tag_equals_ci(target, "img") || tag_equals_ci(target, "audio") ||
                  tag_equals_ci(target, "video") ||
                  tag_equals_ci(target, "source")) &&
                 has_attr(target, "src") && !has_typeof) {
        raw = maybe_resolve_rdfa(trim_ws(get_attr_str(target, "src")),
                                 resolve_urls_, base_url_);
      } else if (has_resource && !has_typeof) {
        raw = maybe_resolve_rdfa(trim_ws(get_attr_str(target, "resource")),
                                 resolve_urls_, base_url_);
      } else {
        raw = normalize_ws_text(xml_char_to_string(xmlNodeGetContent(target)));
      }

      if (has_attr(target, "datatype")) {
        std::string dt = trim_ws(get_attr_str(target, "datatype"));
        if (!dt.empty()) {
          jsoncons::json typed = jsoncons::json::object();
          typed.insert_or_assign("@value", std::move(raw));
          typed.insert_or_assign("@type", expand_rdfa_term(dt, vocab, prefixes));
          return typed;
        }
      }
      return jsoncons::json(std::move(raw));
    };

    if (has_typeof || (has_about && !current_subj)) {
      jsoncons::json new_node = jsoncons::json::object();
      std::string id;
      if (has_about) {
        id = maybe_resolve_rdfa(trim_ws(get_attr_str(el, "about")),
                                resolve_urls_, base_url_);
      } else if (has_resource) {
        id = maybe_resolve_rdfa(trim_ws(get_attr_str(el, "resource")),
                                resolve_urls_, base_url_);
      } else {
        id = "_:b" + std::to_string(blank_counter++);
      }
      new_node.insert_or_assign("@id", std::move(id));

      if (has_typeof) {
        auto types = split_ws(get_attr_str(el, "typeof"));
        if (types.size() == 1) {
          new_node.insert_or_assign(
              "@type", expand_rdfa_term(types[0], vocab, prefixes));
        } else if (types.size() > 1) {
          jsoncons::json t_arr = jsoncons::json::array();
          for (const auto &t : types) {
            t_arr.push_back(expand_rdfa_term(t, vocab, prefixes));
          }
          new_node.insert_or_assign("@type", std::move(t_arr));
        }
      }

      for (xmlNodePtr c = el->children; c != nullptr; c = c->next) {
        if (c->type == XML_ELEMENT_NODE) {
          self(self, c, vocab, prefixes, &new_node, depth + 1);
        }
      }

      if (has_prop && current_subj) {
        for (const auto &p : split_ws(get_attr_str(el, "property"))) {
          add_rdfa_prop(*current_subj, expand_rdfa_term(p, vocab, prefixes),
                        new_node);
        }
      } else {
        items.push_back(std::move(new_node));
      }
      return;
    }

    if (has_prop && current_subj) {
      jsoncons::json val = extract_literal_val(el);
      for (const auto &p : split_ws(get_attr_str(el, "property"))) {
        add_rdfa_prop(*current_subj, expand_rdfa_term(p, vocab, prefixes), val);
      }
    }

    if ((has_rel || has_rev) && current_subj) {
      std::string target_iri;
      if (has_resource) {
        target_iri = maybe_resolve_rdfa(trim_ws(get_attr_str(el, "resource")),
                                        resolve_urls_, base_url_);
      } else if (has_attr(el, "href")) {
        target_iri = maybe_resolve_rdfa(trim_ws(get_attr_str(el, "href")),
                                        resolve_urls_, base_url_);
      }
      if (!target_iri.empty()) {
        if (has_rel) {
          for (const auto &r : split_ws(get_attr_str(el, "rel"))) {
            add_rdfa_prop(*current_subj, expand_rdfa_term(r, vocab, prefixes),
                          jsoncons::json(target_iri));
          }
        }
        if (has_rev) {
          if (!current_subj->contains("@reverse") ||
              !(*current_subj)["@reverse"].is_object()) {
            current_subj->insert_or_assign("@reverse",
                                           jsoncons::json::object());
          }
          auto &rev_obj = (*current_subj)["@reverse"];
          for (const auto &r : split_ws(get_attr_str(el, "rev"))) {
            add_rdfa_prop(rev_obj, expand_rdfa_term(r, vocab, prefixes),
                          jsoncons::json(target_iri));
          }
        }
      }
    }

    for (xmlNodePtr c = el->children; c != nullptr; c = c->next) {
      if (c->type == XML_ELEMENT_NODE) {
        self(self, c, vocab, prefixes, current_subj, depth + 1);
      }
    }
  };

  walk_rdfa(walk_rdfa, node.getRaw(), "", default_rdfa_prefixes(), nullptr, 0);

  if (absl::EqualsIgnoreCase(format_, "common")) {
    jsoncons::json common_items = jsoncons::json::array();
    for (const auto &it : items.array_range()) {
      common_items.push_back(rdfa_node_to_common(it));
    }
    items = std::move(common_items);
  }

  store_step_json(key_, std::move(items), opts_, values, dict);
}

namespace metadata_detail {

namespace {

void push_str_or_array(jsoncons::json &obj, std::string_view key,
                       std::string val, bool always_array = false) {
  if (val.empty()) {
    return;
  }
  if (!obj.contains(key)) {
    if (always_array) {
      jsoncons::json arr = jsoncons::json::array();
      arr.push_back(std::move(val));
      obj.insert_or_assign(key, std::move(arr));
    } else {
      obj.insert_or_assign(key, std::move(val));
    }
  } else if (obj[key].is_array()) {
    obj[key].push_back(std::move(val));
  } else {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(obj[key]));
    arr.push_back(std::move(val));
    obj.insert_or_assign(key, std::move(arr));
  }
}

std::optional<int> parse_int_strict(std::string_view s) {
  if (s.empty()) {
    return std::nullopt;
  }
  int v = 0;
  size_t i = 0;
  bool neg = false;
  if (s[0] == '-') {
    neg = true;
    i = 1;
  }
  if (i >= s.size()) {
    return std::nullopt;
  }
  for (; i < s.size(); ++i) {
    if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
      return std::nullopt;
    }
    v = v * 10 + (s[i] - '0');
  }
  return neg ? -v : v;
}

std::optional<std::pair<double, double>> parse_lat_lon(std::string_view raw,
                                                       char sep) {
  size_t pos = raw.find(sep);
  if (pos == std::string_view::npos) {
    return std::nullopt;
  }
  std::string s1 = trim_ws(raw.substr(0, pos));
  std::string s2 = trim_ws(raw.substr(pos + 1));
  if (s1.empty() || s2.empty()) {
    return std::nullopt;
  }
  try {
    size_t p1 = 0;
    size_t p2 = 0;
    double lat = std::stod(s1, &p1);
    double lon = std::stod(s2, &p2);
    if (p1 == s1.size() && p2 == s2.size()) {
      return std::make_pair(lat, lon);
    }
  } catch (const std::exception &) {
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

std::string maybe_res(std::string_view val, bool resolve_urls,
                      std::string_view base_url) {
  if (!resolve_urls || base_url.empty() || val.empty()) {
    return std::string(val);
  }
  return resolve_url_against(val, base_url);
}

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

jsoncons::json build_link_discovery(xmlNodePtr root,
                                    std::string_view base_url) {
  jsoncons::json rels = jsoncons::json::object();
  jsoncons::json rel_urls = jsoncons::json::object();
  jsoncons::json discovery = jsoncons::json::object();

  std::vector<xmlNodePtr> stack{root};
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (cur->type == XML_ELEMENT_NODE &&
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
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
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
      item.insert_or_assign("url", maybe_res(val, resolve_urls, base_url));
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
        cur.insert_or_assign(sub, maybe_res(val, resolve_urls, base_url));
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
        og_obj.insert_or_assign("url", maybe_res(val, resolve_urls, base_url));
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
                                maybe_res(val, resolve_urls, base_url));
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
          k_lower == "citation_pdf_url" ? maybe_res(val, resolve_urls, base_url)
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
