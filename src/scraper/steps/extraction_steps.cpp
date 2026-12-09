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

// ── DlStep helpers ──────────────────────────────────────────────────────────

struct DlEntry {
  std::string term;
  std::vector<std::string> defs;
};

void collect_dl_entries(lxq::NativeNodePtr parent, std::vector<DlEntry> &entries,
                        std::vector<size_t> &active_indices,
                        bool &saw_dd_in_group, bool normalize_keys,
                        bool trim_values, int depth = 0) {
  if (!parent || depth > kMaxWalkDepth) {
    return;
  }
  for (lxq::NativeNodePtr cur = lxq::dom::firstChild(parent); cur != nullptr;
       cur = lxq::dom::nextSibling(cur)) {
    if (!is_element(cur)) {
      continue;
    }
    if (tag_equals_ci(cur, "dt")) {
      if (saw_dd_in_group) {
        active_indices.clear();
        saw_dd_in_group = false;
      }
      std::string term = lxq::dom::nodeContent(cur);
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
      std::string def = lxq::dom::nodeContent(cur);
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

void set_common_field_attrs(jsoncons::json &f, lxq::NativeNodePtr cur) {
  set_if_non_empty(f, "name", get_attr_str(cur, "name"));
  set_if_non_empty(f, "id", get_attr_str(cur, "id"));
  if (has_attr(cur, "required")) {
    f.insert_or_assign("required", true);
  }
  if (has_attr(cur, "disabled")) {
    f.insert_or_assign("disabled", true);
  }
}

jsoncons::json extract_select_field(lxq::NativeNodePtr cur, bool include_options) {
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

  std::vector<lxq::NativeNodePtr> stack;
  push_element_children_reverse(cur, stack);
  while (!stack.empty()) {
    lxq::NativeNodePtr opt_node = stack.back();
    stack.pop_back();
    if (tag_equals_ci(opt_node, "option")) {
      std::string opt_text =
          trim_ws(lxq::dom::nodeContent(opt_node));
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
      push_element_children_reverse(opt_node, stack);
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

void collect_form_fields(lxq::NativeNodePtr root, jsoncons::json &fields,
                         bool include_hidden, bool include_options,
                         int depth = 0) {
  if (!root || depth > kMaxWalkDepth) {
    return;
  }
  for (lxq::NativeNodePtr cur = lxq::dom::firstChild(root); cur != nullptr;
       cur = lxq::dom::nextSibling(cur)) {
    if (!is_element(cur) || tag_equals_ci(cur, "form")) {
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
                         trim_ws(lxq::dom::nodeContent(cur)));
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
                       trim_ws(lxq::dom::nodeContent(cur)));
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

void set_srcset_field(jsoncons::json &obj, lxq::NativeNodePtr cur,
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

constexpr int kMaxVisibleTextDepth = 128;

void collect_style_pseudo_rules(lxq::NativeNodePtr root,
                                std::vector<PseudoRule> &rules,
                                int depth = 0) {
  if (!root || depth > kMaxVisibleTextDepth) {
    return;
  }
  if (tag_equals_ci(root, "style")) {
    const std::string css = lxq::dom::nodeContent(root);
    if (!css.empty()) {
      parse_css_pseudo_rules(css, rules);
    }
  }
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(root); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    collect_style_pseudo_rules(c, rules, depth + 1);
  }
}

bool matches_simple_selector(lxq::NativeNodePtr node, const std::string &sel) {
  if (!is_element(node) || sel.empty()) {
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

std::string eval_content_expr(lxq::NativeNodePtr node, const std::string &expr) {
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

InlineStyle parse_inline_style(lxq::NativeNodePtr node) {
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
      int parsed_order = 0;
      auto [ptr, ec] =
          std::from_chars(val.data(), val.data() + val.size(), parsed_order);
      if (ec == std::errc{}) {
        st.order = parsed_order;
      }
    }
  }
  st.rtl_bidi = has_rtl && has_bidi_override;
  return st;
}

std::string extract_visible_node(lxq::NativeNodePtr node,
                                 const std::vector<PseudoRule> &rules,
                                 int depth = 0) {
  if (!node || depth > kMaxVisibleTextDepth) {
    return {};
  }
  if (is_text_or_cdata(node)) {
    return std::string(lxq::dom::textData(node));
  }
  if (!is_element(node) || tag_equals_ci(node, "script") ||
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
    for (lxq::NativeNodePtr c = lxq::dom::firstChild(node); c != nullptr;
         c = lxq::dom::nextSibling(c)) {
      if (is_element(c)) {
        const InlineStyle cst = parse_inline_style(c);
        if (!cst.hidden) {
          children.push_back(FlexChild{
              cst.order, idx++, extract_visible_node(c, rules, depth + 1)});
        }
      } else if (is_text_or_cdata(c)) {
        std::string t = extract_visible_node(c, rules, depth + 1);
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
    for (lxq::NativeNodePtr c = lxq::dom::firstChild(node); c != nullptr;
         c = lxq::dom::nextSibling(c)) {
      body += extract_visible_node(c, rules, depth + 1);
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

  lxq::NativeNodePtr dl_raw = node.getRaw();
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

  std::vector<lxq::NativeNodePtr> form_nodes;
  lxq::NativeNodePtr raw = node.getRaw();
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
  for (lxq::NativeNodePtr form_raw : form_nodes) {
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

  std::vector<lxq::NativeNodePtr> stack{node.getRaw()};
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_element(cur)) {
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
                "text", trim_ws(lxq::dom::nodeContent(cur)));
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
    push_element_children_reverse(cur, stack);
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
  std::vector<lxq::NativeNodePtr> stack{node.getRaw()};
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_element(cur)) {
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
    push_element_children_reverse(cur, stack);
  }

  store_step_json(key_, std::move(result), opts_, values, dict);
}

void VisibleTextStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &) {
  if (!node.valid()) {
    return;
  }
  std::vector<PseudoRule> rules;
  if (auto doc = lxq::dom::ownerDoc(node.getRaw())) {
    collect_style_pseudo_rules(lxq::dom::docRoot(doc), rules);
  }
  values.push_back(extract_visible_node(node.getRaw(), rules));
}

namespace {

jsoncons::json extract_list_element(lxq::NativeNodePtr list_node, bool nested,
                                    int depth = 0) {
  jsoncons::json items = jsoncons::json::array();
  if (!list_node || depth > kMaxWalkDepth) {
    return items;
  }
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(list_node); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (!xml_helpers::is_element(c) || !tag_equals_ci(c, "li")) {
      continue;
    }
    if (!nested) {
      items.push_back(trim_ws(lxq::dom::nodeContent(c)));
      continue;
    }

    // Collect own/non-list text + any nested <ul>/<ol> children.
    std::string text;
    jsoncons::json sub_lists = jsoncons::json::array();
    for (lxq::NativeNodePtr lc = lxq::dom::firstChild(c); lc != nullptr;
         lc = lxq::dom::nextSibling(lc)) {
      if (xml_helpers::is_element(lc) &&
          (tag_equals_ci(lc, "ul") || tag_equals_ci(lc, "ol"))) {
        sub_lists.push_back(extract_list_element(lc, nested, depth + 1));
      } else {
        std::string chunk = lxq::dom::nodeContent(lc);
        if (!chunk.empty()) {
          if (!text.empty() && !std::isspace(static_cast<unsigned char>(text.back())) &&
              !std::isspace(static_cast<unsigned char>(chunk.front()))) {
            text.push_back(' ');
          }
          text.append(chunk);
        }
      }
    }
    std::string cleaned = trim_ws(text);
    if (sub_lists.empty()) {
      items.push_back(std::move(cleaned));
    } else {
      jsoncons::json obj = jsoncons::json::object();
      obj.insert_or_assign("text", std::move(cleaned));
      obj.insert_or_assign("items", std::move(sub_lists));
      items.push_back(std::move(obj));
    }
  }
  return items;
}

void collect_lists_recursive(lxq::NativeNodePtr cur, bool nested,
                             jsoncons::json &out, int depth = 0) {
  if (!cur || depth > kMaxWalkDepth) {
    return;
  }
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(cur); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (!xml_helpers::is_element(c)) {
      continue;
    }
    if (tag_equals_ci(c, "ul") || tag_equals_ci(c, "ol")) {
      out.push_back(extract_list_element(c, nested, depth + 1));
    } else {
      collect_lists_recursive(c, nested, out, depth + 1);
    }
  }
}

int parse_heading_level(lxq::NativeNodePtr n) {
  const std::string_view name = lxq::dom::localName(n);
  if (name.size() == 2 && (name[0] == 'h' || name[0] == 'H') &&
      name[1] >= '1' && name[1] <= '6') {
    return name[1] - '0';
  }
  return 0;
}

void collect_headings_recursive(lxq::NativeNodePtr cur, int min_lvl,
                                int max_lvl, jsoncons::json &out,
                                int depth = 0) {
  if (!cur || depth > kMaxWalkDepth) {
    return;
  }
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(cur); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (!xml_helpers::is_element(c)) {
      continue;
    }
    const int lvl = parse_heading_level(c);
    if (lvl >= min_lvl && lvl <= max_lvl) {
      jsoncons::json obj = jsoncons::json::object();
      obj.insert_or_assign("level", lvl);
      obj.insert_or_assign("text", trim_ws(lxq::dom::nodeContent(c)));
      std::string id = get_attr_str(c, "id");
      if (!id.empty()) {
        obj.insert_or_assign("id", std::move(id));
      }
      out.push_back(std::move(obj));
    }
    collect_headings_recursive(c, min_lvl, max_lvl, out, depth + 1);
  }
}

} // namespace

void ListsStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  if (!node.valid()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }
  jsoncons::json result = jsoncons::json::array();
  lxq::NativeNodePtr raw = node.getRaw();
  if (tag_equals_ci(raw, "ul") || tag_equals_ci(raw, "ol")) {
    result.push_back(extract_list_element(raw, nested_));
  } else {
    collect_lists_recursive(raw, nested_, result);
  }
  store_step_json(key_, std::move(result), opts_, values, dict);
}

HeadingsStep::HeadingsStep(std::string_view key, int min_level,
                           int max_level, InsertOptions opts)
    : key_(key), min_level_(min_level), max_level_(max_level), opts_(opts) {
  if (min_level_ < 1 || max_level_ > 6 || min_level_ > max_level_) {
    throw std::invalid_argument(
        "headings: expected 1 <= min_level <= max_level <= 6");
  }
}

void HeadingsStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict) {
  if (!node.valid()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }
  jsoncons::json result = jsoncons::json::array();
  collect_headings_recursive(node.getRaw(), min_level_, max_level_, result);
  store_step_json(key_, std::move(result), opts_, values, dict);
}

} // namespace scraper
