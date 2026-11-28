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
#include <cstdint>
#include <cstdlib>
#include <libxml/HTMLtree.h>
#include <vector>

namespace scraper {

using xml_helpers::get_attr_str;
using xml_helpers::has_attr;
using xml_helpers::has_non_whitespace;
using xml_helpers::normalize_header_key;
using xml_helpers::resolve_url_against;
using xml_helpers::set_if_non_empty;
using xml_helpers::store_step_json;
using xml_helpers::tag_equals_ci;
using xml_helpers::xml_char_to_string;
using xsel::common::trim_ws;
using xsel::common::trim_ws_sv;

namespace {

constexpr int kMaxWalkDepth = 64;

QueryResult select_css(Node node, const char *css) {
  auto sel = SelectorParser::Create(css);
  if (!sel) {
    return {};
  }
  return sel->MatchAll(node);
}

std::vector<std::string> split_ws_tokens(std::string_view s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
      ++i;
    }
    const size_t start = i;
    while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) {
      ++i;
    }
    if (i > start) {
      out.emplace_back(s.substr(start, i - start));
    }
  }
  return out;
}

// ── DlStep helpers ──────────────────────────────────────────────────────────

struct DlEntry {
  std::string term;
  std::vector<std::string> defs;
};

void collect_dl_entries(xmlNodePtr parent, std::vector<DlEntry> &entries,
                        std::vector<size_t> &active_indices,
                        bool &saw_dd_in_group, bool normalize_keys,
                        bool trim_values, int depth = 0) {
  if (!parent || depth > kMaxWalkDepth) {
    return;
  }
  for (xmlNodePtr cur = parent->children; cur != nullptr; cur = cur->next) {
    if (cur->type != XML_ELEMENT_NODE) {
      continue;
    }
    if (tag_equals_ci(cur, "dt")) {
      if (saw_dd_in_group) {
        active_indices.clear();
        saw_dd_in_group = false;
      }
      std::string term = xml_char_to_string(xmlNodeGetContent(cur));
      if (trim_values) {
        term = trim_ws(term);
      }
      if (normalize_keys) {
        term = normalize_header_key(term);
      }
      if (!term.empty()) {
        active_indices.push_back(entries.size());
        entries.push_back(DlEntry{std::move(term), {}});
      }
    } else if (tag_equals_ci(cur, "dd")) {
      std::string def = xml_char_to_string(xmlNodeGetContent(cur));
      if (trim_values) {
        def = trim_ws(def);
      }
      for (size_t idx : active_indices) {
        entries[idx].defs.push_back(def);
      }
      saw_dd_in_group = true;
    } else if (tag_equals_ci(cur, "div")) {
      collect_dl_entries(cur, entries, active_indices, saw_dd_in_group,
                         normalize_keys, trim_values, depth + 1);
    }
  }
}

// ── FormsStep helpers ───────────────────────────────────────────────────────

void set_common_field_attrs(jsoncons::json &f, xmlNodePtr cur) {
  set_if_non_empty(f, "name", get_attr_str(cur, "name"));
  set_if_non_empty(f, "id", get_attr_str(cur, "id"));
  if (has_attr(cur, "required")) {
    f.insert_or_assign("required", true);
  }
  if (has_attr(cur, "disabled")) {
    f.insert_or_assign("disabled", true);
  }
}

jsoncons::json extract_select_field(xmlNodePtr cur, bool include_options) {
  jsoncons::json f = jsoncons::json::object();
  f.insert_or_assign("tag", "select");
  set_common_field_attrs(f, cur);
  const bool is_multiple = has_attr(cur, "multiple");
  if (is_multiple) {
    f.insert_or_assign("multiple", true);
  }

  jsoncons::json opts = jsoncons::json::array();
  std::vector<std::string> selected_vals;
  std::string first_val;
  bool has_first = false;

  std::vector<xmlNodePtr> stack;
  for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
    if (c->type == XML_ELEMENT_NODE) {
      stack.push_back(c);
    }
  }
  while (!stack.empty()) {
    xmlNodePtr opt_node = stack.back();
    stack.pop_back();
    if (tag_equals_ci(opt_node, "option")) {
      std::string opt_text =
          trim_ws(xml_char_to_string(xmlNodeGetContent(opt_node)));
      std::string opt_val = has_attr(opt_node, "value")
                                ? get_attr_str(opt_node, "value")
                                : opt_text;
      const bool selected = has_attr(opt_node, "selected");
      if (!has_first) {
        first_val = opt_val;
        has_first = true;
      }
      if (selected) {
        selected_vals.push_back(opt_val);
      }
      if (include_options) {
        jsoncons::json o = jsoncons::json::object();
        o.insert_or_assign("value", std::move(opt_val));
        o.insert_or_assign("text", std::move(opt_text));
        o.insert_or_assign("selected", selected);
        opts.push_back(std::move(o));
      }
    } else {
      for (xmlNodePtr c = opt_node->last; c != nullptr; c = c->prev) {
        if (c->type == XML_ELEMENT_NODE) {
          stack.push_back(c);
        }
      }
    }
  }

  if (is_multiple) {
    jsoncons::json sel_arr = jsoncons::json::array();
    for (const auto &v : selected_vals) {
      sel_arr.push_back(v);
    }
    f.insert_or_assign("value", std::move(sel_arr));
  } else if (!selected_vals.empty()) {
    f.insert_or_assign("value", selected_vals.front());
  } else if (has_first) {
    f.insert_or_assign("value", first_val);
  }
  if (include_options) {
    f.insert_or_assign("options", std::move(opts));
  }
  return f;
}

void collect_form_fields(xmlNodePtr root, jsoncons::json &fields,
                         bool include_hidden, bool include_options,
                         int depth = 0) {
  if (!root || depth > kMaxWalkDepth) {
    return;
  }
  for (xmlNodePtr cur = root->children; cur != nullptr; cur = cur->next) {
    if (cur->type != XML_ELEMENT_NODE || tag_equals_ci(cur, "form")) {
      continue;
    }
    if (tag_equals_ci(cur, "input")) {
      std::string type =
          absl::AsciiStrToLower(trim_ws(get_attr_str(cur, "type")));
      if (type.empty()) {
        type = "text";
      }
      if (!include_hidden && type == "hidden") {
        continue;
      }
      jsoncons::json f = jsoncons::json::object();
      f.insert_or_assign("tag", "input");
      f.insert_or_assign("type", type);
      set_common_field_attrs(f, cur);
      if (has_attr(cur, "value")) {
        f.insert_or_assign("value", get_attr_str(cur, "value"));
      }
      set_if_non_empty(f, "placeholder", get_attr_str(cur, "placeholder"));
      if (type == "checkbox" || type == "radio") {
        f.insert_or_assign("checked", has_attr(cur, "checked"));
      }
      fields.push_back(std::move(f));
    } else if (tag_equals_ci(cur, "textarea")) {
      jsoncons::json f = jsoncons::json::object();
      f.insert_or_assign("tag", "textarea");
      set_common_field_attrs(f, cur);
      f.insert_or_assign("value",
                         trim_ws(xml_char_to_string(xmlNodeGetContent(cur))));
      set_if_non_empty(f, "placeholder", get_attr_str(cur, "placeholder"));
      fields.push_back(std::move(f));
    } else if (tag_equals_ci(cur, "select")) {
      fields.push_back(extract_select_field(cur, include_options));
    } else if (tag_equals_ci(cur, "button")) {
      jsoncons::json f = jsoncons::json::object();
      f.insert_or_assign("tag", "button");
      std::string type =
          absl::AsciiStrToLower(trim_ws(get_attr_str(cur, "type")));
      f.insert_or_assign("type", type.empty() ? "submit" : type);
      set_if_non_empty(f, "name", get_attr_str(cur, "name"));
      if (has_attr(cur, "value")) {
        f.insert_or_assign("value", get_attr_str(cur, "value"));
      }
      set_if_non_empty(f, "text",
                       trim_ws(xml_char_to_string(xmlNodeGetContent(cur))));
      if (has_attr(cur, "disabled")) {
        f.insert_or_assign("disabled", true);
      }
      fields.push_back(std::move(f));
    } else {
      collect_form_fields(cur, fields, include_hidden, include_options,
                          depth + 1);
    }
  }
}

// ── MicrodataStep helpers ───────────────────────────────────────────────────

xmlNodePtr find_element_by_id(xmlNodePtr root, std::string_view target_id) {
  if (!root || target_id.empty()) {
    return nullptr;
  }
  std::vector<xmlNodePtr> stack{root};
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (cur->type == XML_ELEMENT_NODE &&
        get_attr_str(cur, "id") == target_id) {
      return cur;
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }
  return nullptr;
}

xmlNodePtr doc_root_element(xmlNodePtr n) {
  if (!n) {
    return nullptr;
  }
  if (n->doc) {
    if (xmlNodePtr root = xmlDocGetRootElement(n->doc)) {
      return root;
    }
  }
  xmlNodePtr cur = n;
  while (cur->parent && cur->parent->type == XML_ELEMENT_NODE) {
    cur = cur->parent;
  }
  return cur;
}

std::string maybe_resolve(std::string_view url, bool resolve_urls,
                          std::string_view base_url) {
  if (!resolve_urls || base_url.empty() || url.empty()) {
    return std::string(url);
  }
  return resolve_url_against(url, base_url);
}

void add_microdata_prop(jsoncons::json &obj, const std::string &prop,
                        jsoncons::json val) {
  if (!obj.contains(prop)) {
    obj.insert_or_assign(prop, std::move(val));
  } else if (obj[prop].is_array()) {
    obj[prop].push_back(std::move(val));
  } else {
    jsoncons::json arr = jsoncons::json::array();
    arr.push_back(std::move(obj[prop]));
    arr.push_back(std::move(val));
    obj.insert_or_assign(prop, std::move(arr));
  }
}

jsoncons::json extract_microdata_item(xmlNodePtr item_node, xmlNodePtr doc_root,
                                      bool resolve_urls,
                                      std::string_view base_url,
                                      absl::flat_hash_set<xmlNodePtr> &active,
                                      int depth = 0) {
  jsoncons::json item = jsoncons::json::object();
  if (!item_node || depth > kMaxWalkDepth || active.contains(item_node)) {
    return item;
  }
  active.insert(item_node);

  auto types = split_ws_tokens(get_attr_str(item_node, "itemtype"));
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
                          maybe_resolve(itemid, resolve_urls, base_url));
  }

  auto extract_prop_value = [&](xmlNodePtr el) -> jsoncons::json {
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
      return jsoncons::json(maybe_resolve(trim_ws(get_attr_str(el, "src")),
                                          resolve_urls, base_url));
    }
    if (tag_equals_ci(el, "a") || tag_equals_ci(el, "area") ||
        tag_equals_ci(el, "link")) {
      return jsoncons::json(maybe_resolve(trim_ws(get_attr_str(el, "href")),
                                          resolve_urls, base_url));
    }
    if (tag_equals_ci(el, "object")) {
      return jsoncons::json(maybe_resolve(trim_ws(get_attr_str(el, "data")),
                                          resolve_urls, base_url));
    }
    if (tag_equals_ci(el, "data") || tag_equals_ci(el, "meter")) {
      return jsoncons::json(get_attr_str(el, "value"));
    }
    if (tag_equals_ci(el, "time") && has_attr(el, "datetime")) {
      return jsoncons::json(trim_ws(get_attr_str(el, "datetime")));
    }
    return jsoncons::json(trim_ws(xml_char_to_string(xmlNodeGetContent(el))));
  };

  auto walk_subtree = [&](xmlNodePtr root, bool include_root) {
    std::vector<xmlNodePtr> stack;
    if (include_root) {
      stack.push_back(root);
    } else {
      for (xmlNodePtr c = root->last; c != nullptr; c = c->prev) {
        if (c->type == XML_ELEMENT_NODE) {
          stack.push_back(c);
        }
      }
    }
    while (!stack.empty()) {
      xmlNodePtr cur = stack.back();
      stack.pop_back();
      if (has_attr(cur, "itemprop")) {
        auto props = split_ws_tokens(get_attr_str(cur, "itemprop"));
        jsoncons::json val = extract_prop_value(cur);
        for (const auto &p : props) {
          add_microdata_prop(item, p, val);
        }
      }
      if (!has_attr(cur, "itemscope") || cur == root) {
        for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
          if (c->type == XML_ELEMENT_NODE) {
            stack.push_back(c);
          }
        }
      }
    }
  };

  walk_subtree(item_node, false);

  for (const auto &ref_id :
       split_ws_tokens(get_attr_str(item_node, "itemref"))) {
    if (xmlNodePtr ref_el = find_element_by_id(doc_root, ref_id)) {
      walk_subtree(ref_el, true);
    }
  }

  active.erase(item_node);
  return item;
}

void collect_top_microdata(xmlNodePtr root, xmlNodePtr doc_root,
                           bool resolve_urls, std::string_view base_url,
                           jsoncons::json &out) {
  if (!root) {
    return;
  }
  std::vector<xmlNodePtr> stack{root};
  absl::flat_hash_set<xmlNodePtr> active;
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (cur->type == XML_ELEMENT_NODE && has_attr(cur, "itemscope") &&
        !has_attr(cur, "itemprop")) {
      out.push_back(extract_microdata_item(cur, doc_root, resolve_urls,
                                           base_url, active));
      continue;
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }
}

// ── Media & Links helpers ───────────────────────────────────────────────────

jsoncons::json build_srcset_array(std::string_view srcset_raw,
                                  std::string_view base_url) {
  jsoncons::json arr = jsoncons::json::array();
  for (const auto &c : detail::parse_srcset_candidates(srcset_raw)) {
    jsoncons::json item = jsoncons::json::object();
    item.insert_or_assign("url", resolve_url_against(c.url, base_url));
    item.insert_or_assign("weight", c.weight);
    arr.push_back(std::move(item));
  }
  return arr;
}

void set_srcset_field(jsoncons::json &obj, xmlNodePtr cur,
                      std::string_view base_url, bool parse_srcset) {
  std::string srcset = trim_ws(get_attr_str(cur, "srcset"));
  if (srcset.empty()) {
    return;
  }
  if (parse_srcset) {
    obj.insert_or_assign("srcset", build_srcset_array(srcset, base_url));
  } else {
    obj.insert_or_assign("srcset", std::move(srcset));
  }
}

void collect_pagination_rels(jsoncons::json &pagination,
                             std::string_view rel,
                             const std::string &resolved,
                             bool include_alternate) {
  for (const auto &tok : split_ws_tokens(rel)) {
    const bool is_nav = (tok == "next" || tok == "prev" || tok == "first" ||
                         tok == "last" || tok == "canonical" ||
                         (include_alternate && tok == "alternate"));
    if (is_nav && !pagination.contains(tok)) {
      pagination.insert_or_assign(tok, resolved);
    }
  }
}

// ── ReadabilityStep helpers ─────────────────────────────────────────────────

bool is_boilerplate_node(xmlNodePtr n) {
  if (!n || n->type != XML_ELEMENT_NODE) {
    return false;
  }
  if (tag_equals_ci(n, "script") || tag_equals_ci(n, "style") ||
      tag_equals_ci(n, "noscript") || tag_equals_ci(n, "nav") ||
      tag_equals_ci(n, "footer") || tag_equals_ci(n, "aside") ||
      tag_equals_ci(n, "form") || tag_equals_ci(n, "svg") ||
      tag_equals_ci(n, "template")) {
    return true;
  }
  const std::string meta_str = absl::AsciiStrToLower(
      get_attr_str(n, "class") + " " + get_attr_str(n, "id"));
  if (!meta_str.empty()) {
    static constexpr const char *kNeg[] = {
        "sidebar", "cookie", "banner", "comment", "promo",
        "breadcrumb", "menu", "popup", "modal", "navbar"};
    for (const char *tok : kNeg) {
      if (meta_str.find(tok) != std::string::npos) {
        return true;
      }
    }
  }
  return false;
}

bool is_positive_container(xmlNodePtr n) {
  if (tag_equals_ci(n, "article") || tag_equals_ci(n, "main")) {
    return true;
  }
  const std::string meta_str = absl::AsciiStrToLower(
      get_attr_str(n, "class") + " " + get_attr_str(n, "id"));
  if (!meta_str.empty()) {
    static constexpr const char *kPos[] = {
        "article", "content", "post", "entry", "story", "body", "main"};
    for (const char *tok : kPos) {
      if (meta_str.find(tok) != std::string::npos) {
        return true;
      }
    }
  }
  return false;
}

size_t link_text_length(xmlNodePtr n) {
  size_t len = 0;
  std::vector<xmlNodePtr> stack{n};
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (cur->type == XML_ELEMENT_NODE && tag_equals_ci(cur, "a")) {
      len += trim_ws(xml_char_to_string(xmlNodeGetContent(cur))).size();
      continue;
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }
  return len;
}

double score_readability_container(xmlNodePtr root, size_t min_text_len) {
  double score = is_positive_container(root) ? 50.0 : 0.0;
  if (tag_equals_ci(root, "article")) {
    score += 40.0;
  } else if (tag_equals_ci(root, "main")) {
    score += 20.0;
  }
  std::vector<xmlNodePtr> stack;
  for (xmlNodePtr c = root->last; c != nullptr; c = c->prev) {
    if (c->type == XML_ELEMENT_NODE) {
      stack.push_back(c);
    }
  }
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (is_boilerplate_node(cur)) {
      continue;
    }
    if (tag_equals_ci(cur, "p")) {
      const std::string txt =
          normalizeHtmlText(xml_char_to_string(xmlNodeGetContent(cur)));
      if (txt.size() >= min_text_len && link_text_length(cur) * 2 <= txt.size()) {
        score += static_cast<double>(txt.size());
      }
      continue;
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }
  return score;
}

int heading_level(xmlNodePtr n) {
  if (!n || n->type != XML_ELEMENT_NODE || !n->name) {
    return 0;
  }
  const char *name = reinterpret_cast<const char *>(n->name);
  if ((name[0] == 'h' || name[0] == 'H') && name[1] >= '1' && name[1] <= '6' &&
      name[2] == '\0') {
    return name[1] - '0';
  }
  return 0;
}

size_t count_words(std::string_view s) {
  size_t count = 0;
  bool in_word = false;
  for (unsigned char c : s) {
    if (std::isspace(c)) {
      in_word = false;
    } else if (!in_word) {
      in_word = true;
      ++count;
    }
  }
  return count;
}

std::string serialize_inner_html_clean(xmlNodePtr root) {
  if (!root) {
    return {};
  }
  std::string out;
  for (xmlNodePtr c = root->children; c != nullptr; c = c->next) {
    if (c->type == XML_ELEMENT_NODE && is_boilerplate_node(c)) {
      continue;
    }
    xmlBufferPtr buf = xmlBufferCreate();
    if (buf) {
      if (root->doc) {
        htmlNodeDump(buf, root->doc, c);
      } else {
        xmlNodeDump(buf, nullptr, c, 0, 0);
      }
      if (const xmlChar *content = xmlBufferContent(buf)) {
        out.append(reinterpret_cast<const char *>(content));
      }
      xmlBufferFree(buf);
    }
  }
  return trim_ws(out);
}

// ── VisibleTextStep helpers ─────────────────────────────────────────────────

std::string unescape_css_string(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (size_t i = 0; i < sv.size(); ++i) {
    if (sv[i] == '\\' && i + 1 < sv.size()) {
      size_t j = i + 1;
      uint32_t cp = 0;
      size_t digits = 0;
      while (j < sv.size() && digits < 6) {
        const int nib = xsel::common::hex_nibble(sv[j]);
        if (nib < 0) {
          break;
        }
        cp = (cp << 4) | static_cast<uint32_t>(nib);
        ++j;
        ++digits;
      }
      if (digits > 0) {
        if (j < sv.size() && sv[j] == ' ') {
          ++j;
        }
        (void)xsel::common::append_utf8_codepoint(cp, out);
        i = j - 1;
        continue;
      }
      out.push_back(sv[++i]);
    } else {
      out.push_back(sv[i]);
    }
  }
  return out;
}

struct PseudoRule {
  std::string selector; // #id, .class, or tag
  bool is_after = false;
  std::string content_expr;
};

void parse_css_pseudo_rules(std::string_view css,
                            std::vector<PseudoRule> &rules) {
  size_t pos = 0;
  while (pos < css.size()) {
    const size_t open = css.find('{', pos);
    if (open == std::string::npos) {
      break;
    }
    const size_t close = css.find('}', open + 1);
    if (close == std::string::npos) {
      break;
    }
    const std::string_view sel = trim_ws_sv(css.substr(pos, open - pos));
    const std::string_view body =
        trim_ws_sv(css.substr(open + 1, close - open - 1));
    pos = close + 1;

    bool is_after = false;
    size_t pseudo = sel.find("::before");
    if (pseudo == std::string_view::npos) {
      pseudo = sel.find(":before");
    }
    if (pseudo == std::string_view::npos) {
      pseudo = sel.find("::after");
      if (pseudo == std::string_view::npos) {
        pseudo = sel.find(":after");
      }
      is_after = (pseudo != std::string_view::npos);
    }
    if (pseudo == std::string_view::npos) {
      continue;
    }
    const std::string base_sel = trim_ws(sel.substr(0, pseudo));
    if (base_sel.empty()) {
      continue;
    }
    const std::string body_lower = absl::AsciiStrToLower(body);
    const size_t cpos = body_lower.find("content:");
    if (cpos == std::string::npos) {
      continue;
    }
    const size_t val_start = cpos + 8;
    size_t semi = body.find(';', val_start);
    if (semi == std::string_view::npos) {
      semi = body.size();
    }
    std::string expr = trim_ws(body.substr(val_start, semi - val_start));
    if (!expr.empty()) {
      rules.push_back(PseudoRule{base_sel, is_after, std::move(expr)});
    }
  }
}

void collect_style_pseudo_rules(xmlNodePtr root,
                                std::vector<PseudoRule> &rules) {
  if (!root) {
    return;
  }
  if (tag_equals_ci(root, "style")) {
    const std::string css = xml_char_to_string(xmlNodeGetContent(root));
    if (!css.empty()) {
      parse_css_pseudo_rules(css, rules);
    }
  }
  for (xmlNodePtr c = root->children; c != nullptr; c = c->next) {
    collect_style_pseudo_rules(c, rules);
  }
}

bool matches_simple_selector(xmlNodePtr node, const std::string &sel) {
  if (!node || node->type != XML_ELEMENT_NODE || sel.empty()) {
    return false;
  }
  if (sel[0] == '#') {
    return get_attr_str(node, "id") == std::string_view(sel).substr(1);
  }
  if (sel[0] == '.') {
    const std::string_view target = std::string_view(sel).substr(1);
    const std::string cls = get_attr_str(node, "class");
    for (const auto &tok : split_ws_tokens(cls)) {
      if (tok == target) {
        return true;
      }
    }
    return false;
  }
  return tag_equals_ci(node, sel);
}

std::string eval_content_expr(xmlNodePtr node, const std::string &expr) {
  std::string out;
  size_t i = 0;
  while (i < expr.size()) {
    while (i < expr.size() &&
           std::isspace(static_cast<unsigned char>(expr[i]))) {
      ++i;
    }
    if (i >= expr.size()) {
      break;
    }
    if (expr[i] == '"' || expr[i] == '\'') {
      const char q = expr[i++];
      const size_t start = i;
      while (i < expr.size() && expr[i] != q) {
        if (expr[i] == '\\' && i + 1 < expr.size()) {
          ++i;
        }
        ++i;
      }
      out += unescape_css_string(
          std::string_view(expr).substr(start, i - start));
      if (i < expr.size() && expr[i] == q) {
        ++i;
      }
    } else if (absl::StartsWithIgnoreCase(std::string_view(expr).substr(i),
                                          "attr(")) {
      i += 5;
      const size_t close = expr.find(')', i);
      if (close == std::string::npos) {
        break;
      }
      const std::string attr_name =
          trim_ws(std::string_view(expr).substr(i, close - i));
      out += get_attr_str(node, attr_name.c_str());
      i = close + 1;
    } else {
      ++i;
    }
  }
  return out;
}

struct InlineStyle {
  bool hidden = false;
  bool rtl_bidi = false;
  bool is_flex = false;
  int order = 0;
};

InlineStyle parse_inline_style(xmlNodePtr node) {
  InlineStyle st;
  if (has_attr(node, "hidden")) {
    st.hidden = true;
    return st;
  }
  const std::string raw = get_attr_str(node, "style");
  if (raw.empty()) {
    return st;
  }
  bool has_rtl = false;
  bool has_bidi_override = false;
  size_t pos = 0;
  while (pos < raw.size()) {
    size_t semi = raw.find(';', pos);
    if (semi == std::string::npos) {
      semi = raw.size();
    }
    const std::string_view decl = std::string_view(raw).substr(pos, semi - pos);
    pos = semi + 1;
    const size_t colon = decl.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }
    const std::string prop =
        absl::AsciiStrToLower(trim_ws_sv(decl.substr(0, colon)));
    const std::string val =
        absl::AsciiStrToLower(trim_ws_sv(decl.substr(colon + 1)));
    if (prop == "display") {
      if (val == "none") {
        st.hidden = true;
      } else if (val == "flex" || val == "inline-flex") {
        st.is_flex = true;
      }
    } else if (prop == "visibility" && val == "hidden") {
      st.hidden = true;
    } else if (prop == "opacity" &&
               (val == "0" || val == "0.0" || val == ".0")) {
      st.hidden = true;
    } else if (prop == "font-size" &&
               (val == "0" || val == "0px" || val == "0em" || val == "0rem")) {
      st.hidden = true;
    } else if (prop == "direction" && val == "rtl") {
      has_rtl = true;
    } else if (prop == "unicode-bidi" && val == "bidi-override") {
      has_bidi_override = true;
    } else if (prop == "order") {
      st.order = std::atoi(val.c_str());
    }
  }
  st.rtl_bidi = has_rtl && has_bidi_override;
  return st;
}

std::string extract_visible_node(xmlNodePtr node,
                                 const std::vector<PseudoRule> &rules) {
  if (!node) {
    return {};
  }
  if (node->type == XML_TEXT_NODE || node->type == XML_CDATA_SECTION_NODE) {
    return node->content ? reinterpret_cast<const char *>(node->content)
                         : std::string{};
  }
  if (node->type != XML_ELEMENT_NODE || tag_equals_ci(node, "script") ||
      tag_equals_ci(node, "style") || tag_equals_ci(node, "noscript") ||
      tag_equals_ci(node, "template")) {
    return {};
  }

  const InlineStyle st = parse_inline_style(node);
  if (st.hidden) {
    return {};
  }

  std::string before_text;
  std::string after_text;
  for (const auto &r : rules) {
    if (matches_simple_selector(node, r.selector)) {
      if (r.is_after) {
        after_text += eval_content_expr(node, r.content_expr);
      } else {
        before_text += eval_content_expr(node, r.content_expr);
      }
    }
  }

  std::string body;
  if (st.is_flex) {
    struct FlexChild {
      int order;
      size_t idx;
      std::string text;
    };
    std::vector<FlexChild> children;
    size_t idx = 0;
    for (xmlNodePtr c = node->children; c != nullptr; c = c->next) {
      if (c->type == XML_ELEMENT_NODE) {
        const InlineStyle cst = parse_inline_style(c);
        if (!cst.hidden) {
          children.push_back(
              FlexChild{cst.order, idx++, extract_visible_node(c, rules)});
        }
      } else if (c->type == XML_TEXT_NODE ||
                 c->type == XML_CDATA_SECTION_NODE) {
        std::string t = extract_visible_node(c, rules);
        if (has_non_whitespace(t)) {
          children.push_back(FlexChild{0, idx++, std::move(t)});
        }
      }
    }
    std::stable_sort(children.begin(), children.end(),
                     [](const FlexChild &a, const FlexChild &b) {
                       return a.order < b.order;
                     });
    for (const auto &ch : children) {
      body += ch.text;
    }
  } else {
    for (xmlNodePtr c = node->children; c != nullptr; c = c->next) {
      body += extract_visible_node(c, rules);
    }
  }

  std::string total = before_text + body + after_text;
  if (st.rtl_bidi) {
    total = xsel::common::reverse_utf8(total);
  }
  return total;
}

} // namespace

// ── Step::apply implementations ─────────────────────────────────────────────

void DlStep::apply(Node node, std::vector<std::string> &values,
                   jsoncons::json &dict) {
  if (!node.valid()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  xmlNodePtr dl_raw = node.getRaw();
  if (!tag_equals_ci(dl_raw, "dl")) {
    auto found = select_css(node, "dl");
    if (found.empty() || !found.front()) {
      if (!key_.empty()) {
        values.clear();
      }
      return;
    }
    dl_raw = found.front()->getRaw();
  }
  if (!dl_raw) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  std::vector<DlEntry> entries;
  std::vector<size_t> active_indices;
  bool saw_dd_in_group = false;
  collect_dl_entries(dl_raw, entries, active_indices, saw_dd_in_group,
                     normalize_keys_, trim_values_);

  jsoncons::json result = jsoncons::json::object();
  absl::flat_hash_set<std::string> seen;
  for (const auto &entry : entries) {
    std::string unique_key = entry.term;
    int suffix = 1;
    while (seen.contains(unique_key)) {
      unique_key = entry.term + "_" + std::to_string(++suffix);
    }
    seen.insert(unique_key);

    if (collapse_single_ && entry.defs.size() <= 1) {
      result.insert_or_assign(
          unique_key, entry.defs.empty() ? std::string{} : entry.defs.front());
    } else {
      jsoncons::json arr = jsoncons::json::array();
      for (const auto &d : entry.defs) {
        arr.push_back(d);
      }
      result.insert_or_assign(unique_key, std::move(arr));
    }
  }

  store_step_json(key_, std::move(result), opts_, values, dict);
}

void FormsStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  if (!node.valid()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  std::vector<xmlNodePtr> form_nodes;
  xmlNodePtr raw = node.getRaw();
  if (tag_equals_ci(raw, "form")) {
    form_nodes.push_back(raw);
  } else {
    for (const auto &f : select_css(node, "form")) {
      if (f.valid() && f.getRaw()) {
        form_nodes.push_back(f.getRaw());
      }
    }
  }

  jsoncons::json result = jsoncons::json::array();
  for (xmlNodePtr form_raw : form_nodes) {
    jsoncons::json form_obj = jsoncons::json::object();
    set_if_non_empty(form_obj, "id", get_attr_str(form_raw, "id"));
    set_if_non_empty(form_obj, "name", get_attr_str(form_raw, "name"));

    std::string action = trim_ws(get_attr_str(form_raw, "action"));
    if (!action.empty() && !base_url_.empty()) {
      action = resolve_url_against(action, base_url_);
    }
    form_obj.insert_or_assign("action", std::move(action));

    std::string method =
        absl::AsciiStrToUpper(trim_ws(get_attr_str(form_raw, "method")));
    form_obj.insert_or_assign("method", method.empty() ? "GET" : method);

    set_if_non_empty(form_obj, "enctype", get_attr_str(form_raw, "enctype"));

    jsoncons::json fields = jsoncons::json::array();
    collect_form_fields(form_raw, fields, include_hidden_, include_options_);
    form_obj.insert_or_assign("fields", std::move(fields));

    result.push_back(std::move(form_obj));
  }

  store_step_json(key_, std::move(result), opts_, values, dict);
}

void MicrodataStep::apply(Node node, std::vector<std::string> &values,
                          jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }
  jsoncons::json result = jsoncons::json::array();
  xmlNodePtr raw = node.getRaw();
  collect_top_microdata(raw, doc_root_element(raw), resolve_urls_, base_url_,
                        result);
  if (absl::EqualsIgnoreCase(format_, "spec") ||
      absl::EqualsIgnoreCase(format_, "common")) {
    const bool is_spec = absl::EqualsIgnoreCase(format_, "spec");
    auto convert_item = [&](auto &self,
                            const jsoncons::json &it) -> jsoncons::json {
      if (!it.is_object()) {
        return it;
      }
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
      for (const auto &kv : it.object_range()) {
        if (kv.key() == "@type" || kv.key() == "@id") {
          continue;
        }
        if (is_spec) {
          jsoncons::json parr = jsoncons::json::array();
          if (kv.value().is_array()) {
            for (const auto &el : kv.value().array_range()) {
              parr.push_back(el.is_object() ? self(self, el) : el);
            }
          } else {
            parr.push_back(kv.value().is_object() ? self(self, kv.value())
                                                  : kv.value());
          }
          props.insert_or_assign(kv.key(), std::move(parr));
        } else {
          if (kv.value().is_array()) {
            jsoncons::json parr = jsoncons::json::array();
            for (const auto &el : kv.value().array_range()) {
              parr.push_back(el.is_object() ? self(self, el) : el);
            }
            out.insert_or_assign(kv.key(), std::move(parr));
          } else {
            out.insert_or_assign(
                kv.key(),
                kv.value().is_object() ? self(self, kv.value()) : kv.value());
          }
        }
      }
      if (is_spec) {
        out.insert_or_assign("properties", std::move(props));
      }
      return out;
    };
    jsoncons::json items = jsoncons::json::array();
    for (const auto &it : result.array_range()) {
      items.push_back(convert_item(convert_item, it));
    }
    jsoncons::json wrapper = jsoncons::json::object();
    wrapper.insert_or_assign("items", std::move(items));
    store_step_json(key_, std::move(wrapper), opts_, values, dict);
    return;
  }
  store_step_json(key_, std::move(result), opts_, values, dict);
}

void ExtractLinksStep::apply(Node node, std::vector<std::string> &values,
                             jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  jsoncons::json links = jsoncons::json::array();
  jsoncons::json pagination = jsoncons::json::object();
  absl::flat_hash_set<std::string> seen_hrefs;

  std::vector<xmlNodePtr> stack{node.getRaw()};
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (cur->type == XML_ELEMENT_NODE) {
      if (tag_equals_ci(cur, "a") && has_attr(cur, "href")) {
        const std::string href = trim_ws(get_attr_str(cur, "href"));
        if (!href.empty()) {
          std::string resolved = resolve_url_against(href, base_url_);
          const std::string rel =
              absl::AsciiStrToLower(trim_ws(get_attr_str(cur, "rel")));
          if (!rel.empty()) {
            collect_pagination_rels(pagination, rel, resolved,
                                    /*include_alternate=*/false);
          }
          if (!unique_ || seen_hrefs.insert(resolved).second) {
            jsoncons::json obj = jsoncons::json::object();
            obj.insert_or_assign("href", std::move(resolved));
            obj.insert_or_assign(
                "text", trim_ws(xml_char_to_string(xmlNodeGetContent(cur))));
            set_if_non_empty(obj, "rel", rel);
            set_if_non_empty(obj, "title",
                             trim_ws(get_attr_str(cur, "title")));
            set_if_non_empty(obj, "target",
                             trim_ws(get_attr_str(cur, "target")));
            links.push_back(std::move(obj));
          }
        }
      } else if (include_rel_links_ && tag_equals_ci(cur, "link") &&
                 has_attr(cur, "href") && has_attr(cur, "rel")) {
        const std::string href = trim_ws(get_attr_str(cur, "href"));
        if (!href.empty()) {
          const std::string resolved = resolve_url_against(href, base_url_);
          const std::string rel =
              absl::AsciiStrToLower(trim_ws(get_attr_str(cur, "rel")));
          collect_pagination_rels(pagination, rel, resolved,
                                  /*include_alternate=*/true);
        }
      }
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }

  jsoncons::json result = jsoncons::json::object();
  result.insert_or_assign("links", std::move(links));
  result.insert_or_assign("pagination", std::move(pagination));
  if (absl::EqualsIgnoreCase(format_, "spec") ||
      absl::EqualsIgnoreCase(format_, "common")) {
    jsoncons::json disc =
        metadata_detail::build_link_discovery(node.getRaw(), base_url_);
    if (disc.contains("rels")) {
      result.insert_or_assign("rels", disc["rels"]);
    }
    if (disc.contains("rel-urls")) {
      result.insert_or_assign("rel-urls", disc["rel-urls"]);
    }
    if (disc.contains("discovery")) {
      result.insert_or_assign("discovery", disc["discovery"]);
    }
  }
  store_step_json(key_, std::move(result), opts_, values, dict);
}

void ExtractMediaStep::apply(Node node, std::vector<std::string> &values,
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
    if (cur->type == XML_ELEMENT_NODE) {
      if (tag_equals_ci(cur, "img") || tag_equals_ci(cur, "source")) {
        const bool is_img = tag_equals_ci(cur, "img");
        jsoncons::json obj = jsoncons::json::object();
        obj.insert_or_assign("tag", is_img ? "img" : "source");
        const std::string src = trim_ws(get_attr_str(cur, "src"));
        if (!src.empty()) {
          obj.insert_or_assign("src", resolve_url_against(src, base_url_));
        }
        if (is_img) {
          set_if_non_empty(obj, "alt", trim_ws(get_attr_str(cur, "alt")));
          set_if_non_empty(obj, "width", trim_ws(get_attr_str(cur, "width")));
          set_if_non_empty(obj, "height", trim_ws(get_attr_str(cur, "height")));
        } else {
          set_if_non_empty(obj, "type", trim_ws(get_attr_str(cur, "type")));
          set_if_non_empty(obj, "media", trim_ws(get_attr_str(cur, "media")));
        }
        set_srcset_field(obj, cur, base_url_, parse_srcset_);
        result.push_back(std::move(obj));
      } else if (tag_equals_ci(cur, "video") || tag_equals_ci(cur, "audio")) {
        jsoncons::json obj = jsoncons::json::object();
        obj.insert_or_assign("tag",
                             tag_equals_ci(cur, "video") ? "video" : "audio");
        const std::string src = trim_ws(get_attr_str(cur, "src"));
        if (!src.empty()) {
          obj.insert_or_assign("src", resolve_url_against(src, base_url_));
        }
        const std::string poster = trim_ws(get_attr_str(cur, "poster"));
        if (!poster.empty()) {
          obj.insert_or_assign("poster",
                               resolve_url_against(poster, base_url_));
        }
        if (has_attr(cur, "controls")) {
          obj.insert_or_assign("controls", true);
        }
        result.push_back(std::move(obj));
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

void ReadabilityStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  xmlNodePtr root = node.getRaw();
  xmlNodePtr best = root;
  double best_score = 0.0;

  std::vector<xmlNodePtr> stack{root};
  while (!stack.empty()) {
    xmlNodePtr cur = stack.back();
    stack.pop_back();
    if (cur->type != XML_ELEMENT_NODE || is_boilerplate_node(cur)) {
      continue;
    }
    if (tag_equals_ci(cur, "article") || tag_equals_ci(cur, "main") ||
        tag_equals_ci(cur, "section") || tag_equals_ci(cur, "div")) {
      const double s = score_readability_container(cur, min_text_len_);
      if (s > best_score) {
        best_score = s;
        best = cur;
      }
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        stack.push_back(c);
      }
    }
  }

  std::vector<std::string> blocks;
  std::string first_h1;
  std::string excerpt;
  jsoncons::json headings = jsoncons::json::array();

  std::vector<xmlNodePtr> walk{best};
  while (!walk.empty()) {
    xmlNodePtr cur = walk.back();
    walk.pop_back();
    if (cur->type != XML_ELEMENT_NODE || is_boilerplate_node(cur)) {
      continue;
    }
    if (const int h_lvl = heading_level(cur); h_lvl > 0) {
      std::string txt =
          normalizeHtmlText(xml_char_to_string(xmlNodeGetContent(cur)));
      if (!txt.empty()) {
        if (h_lvl == 1 && first_h1.empty()) {
          first_h1 = txt;
        }
        if (include_headings_) {
          jsoncons::json h_obj = jsoncons::json::object();
          h_obj.insert_or_assign("level", h_lvl);
          h_obj.insert_or_assign("text", txt);
          headings.push_back(std::move(h_obj));
        }
        blocks.push_back(std::move(txt));
      }
      continue;
    }
    if (tag_equals_ci(cur, "p") || tag_equals_ci(cur, "blockquote") ||
        tag_equals_ci(cur, "li") || tag_equals_ci(cur, "pre")) {
      std::string txt =
          normalizeHtmlText(xml_char_to_string(xmlNodeGetContent(cur)));
      if (!txt.empty() &&
          (txt.size() >= min_text_len_ || tag_equals_ci(cur, "p"))) {
        if (excerpt.empty() && tag_equals_ci(cur, "p")) {
          excerpt = txt;
        }
        blocks.push_back(std::move(txt));
      }
      continue;
    }
    for (xmlNodePtr c = cur->last; c != nullptr; c = c->prev) {
      if (c->type == XML_ELEMENT_NODE) {
        walk.push_back(c);
      }
    }
  }

  std::string title = first_h1;
  if (title.empty()) {
    auto titles = select_css(node, "title");
    if (!titles.empty() && titles.front() && titles.front()->valid()) {
      title = trim_ws(titles.front()->Text().value_or(""));
    }
  }

  std::string text = absl::StrJoin(blocks, "\n\n");
  jsoncons::json result = jsoncons::json::object();
  result.insert_or_assign("title", std::move(title));
  result.insert_or_assign("excerpt", std::move(excerpt));
  result.insert_or_assign("word_count",
                          static_cast<int64_t>(count_words(text)));
  result.insert_or_assign("char_count", static_cast<int64_t>(text.size()));
  result.insert_or_assign("text", std::move(text));
  if (include_headings_) {
    result.insert_or_assign("headings", std::move(headings));
  }
  if (include_html_) {
    result.insert_or_assign("html", serialize_inner_html_clean(best));
  }

  store_step_json(key_, std::move(result), opts_, values, dict);
}

void VisibleTextStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &) {
  if (!node.valid()) {
    return;
  }
  std::vector<PseudoRule> rules;
  if (node.getRaw()->doc) {
    collect_style_pseudo_rules(xmlDocGetRootElement(node.getRaw()->doc), rules);
  }
  values.push_back(extract_visible_node(node.getRaw(), rules));
}

} // namespace scraper
