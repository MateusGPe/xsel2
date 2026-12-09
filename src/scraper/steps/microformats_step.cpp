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

namespace {

constexpr int kMaxMf2Depth = 64;

bool is_mf2_prefix(std::string_view cls, std::string_view prefix) {
  return cls.size() > prefix.size() && absl::StartsWith(cls, prefix);
}

std::string serialize_inner_html(lxq::NativeNodePtr el) {
  if (!el) {
    return {};
  }
  return trim_ws(lxq::dom::innerHtml(el));
}

std::optional<std::string> extract_value_class_pattern(lxq::NativeNodePtr el) {
  std::string acc;
  bool found = false;
  std::vector<lxq::NativeNodePtr> stack;
  push_element_children_reverse(el, stack);
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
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
        acc += trim_ws(lxq::dom::nodeContent(cur));
      }
      found = true;
      continue;
    }
    push_element_children_reverse(cur, stack);
  }
  if (!found) {
    return std::nullopt;
  }
  return acc;
}

std::string extract_mf2_p_value(lxq::NativeNodePtr el) {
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
  return normalizeHtmlText(lxq::dom::nodeContent(el));
}

std::string extract_mf2_u_value(lxq::NativeNodePtr el, std::string_view base_url) {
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
    raw = normalizeHtmlText(lxq::dom::nodeContent(el));
  }
  if (raw.empty()) {
    return {};
  }
  return resolve_url_against(raw, base_url);
}

std::string extract_mf2_dt_value(lxq::NativeNodePtr el) {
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
  return normalizeHtmlText(lxq::dom::nodeContent(el));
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

jsoncons::json parse_mf2_item(lxq::NativeNodePtr root,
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
    auto walk = [&](auto &self, lxq::NativeNodePtr el, int walk_depth) -> void {
      if (walk_depth > kMaxMf2Depth) {
        return;
      }
      for (lxq::NativeNodePtr c = lxq::dom::firstChild(el); c != nullptr;
           c = lxq::dom::nextSibling(c)) {
        if (!is_element(c)) {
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
                normalizeHtmlText(lxq::dom::nodeContent(c)));
            add_mf2_prop(props, pname, std::move(eobj));
          }
        }

        self(self, c, walk_depth + 1);
      }
    };
    walk(walk, root, 0);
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

  auto collect_rels = [&](lxq::NativeNodePtr el) {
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

  auto walk_top = [&](auto &self, lxq::NativeNodePtr el,
                      int walk_depth) -> void {
    if (!is_element(el) || walk_depth > kMaxMf2Depth) {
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
      std::vector<lxq::NativeNodePtr> stack{el};
      while (!stack.empty()) {
        lxq::NativeNodePtr cur = stack.back();
        stack.pop_back();
        if (cur != el) {
          collect_rels(cur);
        }
        push_element_children_reverse(cur, stack);
      }
      return;
    }
    for (lxq::NativeNodePtr c = lxq::dom::firstChild(el); c != nullptr;
         c = lxq::dom::nextSibling(c)) {
      if (is_element(c)) {
        self(self, c, walk_depth + 1);
      }
    }
  };

  walk_top(walk_top, node.getRaw(), 0);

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

} // namespace scraper
