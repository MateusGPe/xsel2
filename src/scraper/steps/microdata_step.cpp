#include "scraper/steps/extraction_steps.hpp"
#include "common/hex_utils.hpp"
#include "common/string_utils.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/container/flat_hash_set.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/str_join.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace scraper {

using xml_helpers::get_attr_str;
using xml_helpers::has_attr;
using xml_helpers::has_non_whitespace;
using xml_helpers::normalize_header_key;
using xml_helpers::resolve_url_against;
using xml_helpers::add_or_append_json;
using xml_helpers::push_element_children_reverse;
using xml_helpers::select_css;
using xml_helpers::set_if_non_empty;
using xml_helpers::split_ws_tokens;
using xml_helpers::store_step_json;
using xml_helpers::tag_equals_ci;
using xml_helpers::is_element;
using xml_helpers::is_text_or_cdata;
using xml_helpers::push_element_children_reverse;
using xsel::common::trim_ws;
using xsel::common::trim_ws_sv;

namespace {

constexpr int kMaxWalkDepth = 64;

// ── MicrodataStep helpers ───────────────────────────────────────────────────

lxq::NativeNodePtr find_element_by_id(lxq::NativeNodePtr root, std::string_view target_id) {
  if (!root || target_id.empty()) {
    return nullptr;
  }
  std::vector<lxq::NativeNodePtr> stack{root};
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_element(cur) &&
        get_attr_str(cur, "id") == target_id) {
      return cur;
    }
    push_element_children_reverse(cur, stack);
  }
  return nullptr;
}

lxq::NativeNodePtr doc_root_element(lxq::NativeNodePtr n) {
  if (!n) {
    return nullptr;
  }
  if (auto doc = lxq::dom::ownerDoc(n)) {
    if (lxq::NativeNodePtr root = lxq::dom::docRoot(doc)) {
      return root;
    }
  }
  lxq::NativeNodePtr cur = n;
  while (lxq::NativeNodePtr p = lxq::dom::parent(cur)) {
    if (!is_element(p)) {
      break;
    }
    cur = p;
  }
  return cur;
}

using xml_helpers::maybe_resolve_url;

void add_microdata_prop(jsoncons::json &obj, std::string_view prop,
                        jsoncons::json val) {
  add_or_append_json(obj, prop, std::move(val));
}

jsoncons::json extract_microdata_item(lxq::NativeNodePtr item_node, lxq::NativeNodePtr doc_root,
                                      bool resolve_urls,
                                      std::string_view base_url,
                                      absl::flat_hash_set<lxq::NativeNodePtr> &active,
                                      int depth = 0) {
  jsoncons::json item = jsoncons::json::object();
  if (!item_node || depth > kMaxWalkDepth || active.contains(item_node)) {
    return item;
  }
  active.insert(item_node);

  const std::string itemtype_attr = get_attr_str(item_node, "itemtype");
  auto types = split_ws_tokens(itemtype_attr);
  if (types.size() == 1) {
    item.insert_or_assign("@type", types.front());
  } else if (types.size() > 1) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &t : types) {
      arr.push_back(t);
    }
    item.insert_or_assign("@type", std::move(arr));
  }

  std::string itemid = trim_ws(get_attr_str(item_node, "itemid"));
  if (!itemid.empty()) {
    item.insert_or_assign("@id",
                          maybe_resolve_url(itemid, resolve_urls, base_url));
  }

  auto extract_prop_value = [&](lxq::NativeNodePtr el) -> jsoncons::json {
    if (has_attr(el, "itemscope")) {
      return extract_microdata_item(el, doc_root, resolve_urls, base_url,
                                    active, depth + 1);
    }
    if (tag_equals_ci(el, "meta")) {
      return jsoncons::json(get_attr_str(el, "content"));
    }
    if (tag_equals_ci(el, "audio") || tag_equals_ci(el, "embed") ||
        tag_equals_ci(el, "iframe") || tag_equals_ci(el, "img") ||
        tag_equals_ci(el, "source") || tag_equals_ci(el, "track") ||
        tag_equals_ci(el, "video")) {
      return jsoncons::json(maybe_resolve_url(trim_ws(get_attr_str(el, "src")),
                                          resolve_urls, base_url));
    }
    if (tag_equals_ci(el, "a") || tag_equals_ci(el, "area") ||
        tag_equals_ci(el, "link")) {
      return jsoncons::json(maybe_resolve_url(trim_ws(get_attr_str(el, "href")),
                                          resolve_urls, base_url));
    }
    if (tag_equals_ci(el, "object")) {
      return jsoncons::json(maybe_resolve_url(trim_ws(get_attr_str(el, "data")),
                                          resolve_urls, base_url));
    }
    if (tag_equals_ci(el, "data") || tag_equals_ci(el, "meter")) {
      return jsoncons::json(get_attr_str(el, "value"));
    }
    if (tag_equals_ci(el, "time") && has_attr(el, "datetime")) {
      return jsoncons::json(trim_ws(get_attr_str(el, "datetime")));
    }
    return jsoncons::json(trim_ws(lxq::dom::nodeContent(el)));
  };

  auto walk_subtree = [&](lxq::NativeNodePtr root, bool include_root) {
    std::vector<lxq::NativeNodePtr> stack;
    if (include_root) {
      stack.push_back(root);
    } else {
      push_element_children_reverse(root, stack);
    }
    while (!stack.empty()) {
      lxq::NativeNodePtr cur = stack.back();
      stack.pop_back();
      if (has_attr(cur, "itemprop")) {
        const std::string itemprop_attr = get_attr_str(cur, "itemprop");
        auto props = split_ws_tokens(itemprop_attr);
        jsoncons::json val = extract_prop_value(cur);
        for (const auto &p : props) {
          add_microdata_prop(item, p, val);
        }
      }
      if (!has_attr(cur, "itemscope") || cur == root) {
        push_element_children_reverse(cur, stack);
      }
    }
  };

  walk_subtree(item_node, false);

  const std::string itemref_attr = get_attr_str(item_node, "itemref");
  for (const auto &ref_id : split_ws_tokens(itemref_attr)) {
    if (lxq::NativeNodePtr ref_el = find_element_by_id(doc_root, ref_id)) {
      walk_subtree(ref_el, true);
    }
  }

  active.erase(item_node);
  return item;
}

void collect_top_microdata(lxq::NativeNodePtr root, lxq::NativeNodePtr doc_root,
                           bool resolve_urls, std::string_view base_url,
                           jsoncons::json &out) {
  if (!root) {
    return;
  }
  std::vector<lxq::NativeNodePtr> stack{root};
  absl::flat_hash_set<lxq::NativeNodePtr> active;
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_element(cur) && has_attr(cur, "itemscope") &&
        !has_attr(cur, "itemprop")) {
      out.push_back(extract_microdata_item(cur, doc_root, resolve_urls,
                                           base_url, active));
      continue;
    }
    push_element_children_reverse(cur, stack);
  }
}


} // namespace

void MicrodataStep::apply(Node node, std::vector<std::string> &values,
                          jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }
  jsoncons::json result = jsoncons::json::array();
  lxq::NativeNodePtr raw = node.getRaw();
  collect_top_microdata(raw, doc_root_element(raw), resolve_urls_, base_url_,
                        result);
  if (absl::EqualsIgnoreCase(format_, "spec") ||
      absl::EqualsIgnoreCase(format_, "common")) {
    const bool is_spec = absl::EqualsIgnoreCase(format_, "spec");
    auto convert_item = [&](auto &self, const jsoncons::json &it,
                            int depth) -> jsoncons::json {
      if (!it.is_object() || depth > kMaxWalkDepth) {
        return it;
      }
      auto convert_val = [&](const jsoncons::json &v) -> jsoncons::json {
        return v.is_object() ? self(self, v, depth + 1) : v;
      };
      jsoncons::json out = jsoncons::json::object();
      if (it.contains("@type")) {
        if (is_spec) {
          jsoncons::json tarr = jsoncons::json::array();
          if (it["@type"].is_string()) {
            tarr.push_back(it["@type"]);
          } else if (it["@type"].is_array()) {
            tarr = it["@type"];
          }
          out.insert_or_assign("type", std::move(tarr));
        } else {
          out.insert_or_assign("type", it["@type"]);
        }
      }
      if (it.contains("@id")) {
        out.insert_or_assign("id", it["@id"]);
      }
      jsoncons::json props = jsoncons::json::object();
      jsoncons::json &dest = is_spec ? props : out;
      for (const auto &kv : it.object_range()) {
        if (kv.key() == "@type" || kv.key() == "@id") {
          continue;
        }
        if (is_spec || kv.value().is_array()) {
          jsoncons::json parr = jsoncons::json::array();
          if (kv.value().is_array()) {
            parr.reserve(kv.value().size());
            for (const auto &el : kv.value().array_range()) {
              parr.push_back(convert_val(el));
            }
          } else {
            parr.push_back(convert_val(kv.value()));
          }
          dest.insert_or_assign(kv.key(), std::move(parr));
        } else {
          dest.insert_or_assign(kv.key(), convert_val(kv.value()));
        }
      }
      if (is_spec) {
        out.insert_or_assign("properties", std::move(props));
      }
      return out;
    };
    jsoncons::json items = jsoncons::json::array();
    for (const auto &it : result.array_range()) {
      items.push_back(convert_item(convert_item, it, 0));
    }
    jsoncons::json wrapper = jsoncons::json::object();
    wrapper.insert_or_assign("items", std::move(items));
    store_step_json(key_, std::move(wrapper), opts_, values, dict);
    return;
  }
  store_step_json(key_, std::move(result), opts_, values, dict);
}


} // namespace scraper
