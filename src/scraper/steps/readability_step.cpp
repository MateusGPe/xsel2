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

// ── ReadabilityStep helpers ─────────────────────────────────────────────────

bool is_boilerplate_node(lxq::NativeNodePtr n) {
  if (!is_element(n)) {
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

bool is_positive_container(lxq::NativeNodePtr n) {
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

size_t link_text_length(lxq::NativeNodePtr n) {
  size_t len = 0;
  std::vector<lxq::NativeNodePtr> stack{n};
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_element(cur) && tag_equals_ci(cur, "a")) {
      len += trim_ws(lxq::dom::nodeContent(cur)).size();
      continue;
    }
    push_element_children_reverse(cur, stack);
  }
  return len;
}

double score_readability_container(lxq::NativeNodePtr root, size_t min_text_len) {
  double score = is_positive_container(root) ? 50.0 : 0.0;
  if (tag_equals_ci(root, "article")) {
    score += 40.0;
  } else if (tag_equals_ci(root, "main")) {
    score += 20.0;
  }
  std::vector<lxq::NativeNodePtr> stack;
  push_element_children_reverse(root, stack);
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_boilerplate_node(cur)) {
      continue;
    }
    if (tag_equals_ci(cur, "p")) {
      const std::string txt =
          normalizeHtmlText(lxq::dom::nodeContent(cur));
      if (txt.size() >= min_text_len && link_text_length(cur) * 2 <= txt.size()) {
        score += static_cast<double>(txt.size());
      }
      continue;
    }
    push_element_children_reverse(cur, stack);
  }
  return score;
}

int heading_level(lxq::NativeNodePtr n) {
  if (!is_element(n)) {
    return 0;
  }
  const std::string_view name = lxq::dom::localName(n);
  if (name.size() == 2 && (name[0] == 'h' || name[0] == 'H') &&
      name[1] >= '1' && name[1] <= '6') {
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

std::string serialize_inner_html_clean(lxq::NativeNodePtr root) {
  if (!root) {
    return {};
  }
  std::string out;
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(root); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (is_element(c) && is_boilerplate_node(c)) {
      continue;
    }
    out.append(lxq::dom::outerHtml(c));
  }
  return trim_ws(out);
}


} // namespace

void ReadabilityStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  lxq::NativeNodePtr root = node.getRaw();
  lxq::NativeNodePtr best = root;
  double best_score = 0.0;

  std::vector<lxq::NativeNodePtr> stack{root};
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (!is_element(cur) || is_boilerplate_node(cur)) {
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
    push_element_children_reverse(cur, stack);
  }

  std::vector<std::string> blocks;
  std::string first_h1;
  std::string excerpt;
  jsoncons::json headings = jsoncons::json::array();

  std::vector<lxq::NativeNodePtr> walk{best};
  while (!walk.empty()) {
    lxq::NativeNodePtr cur = walk.back();
    walk.pop_back();
    if (!is_element(cur) || is_boilerplate_node(cur)) {
      continue;
    }
    if (const int h_lvl = heading_level(cur); h_lvl > 0) {
      std::string txt =
          normalizeHtmlText(lxq::dom::nodeContent(cur));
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
          normalizeHtmlText(lxq::dom::nodeContent(cur));
      if (!txt.empty() &&
          (txt.size() >= min_text_len_ || tag_equals_ci(cur, "p"))) {
        if (excerpt.empty() && tag_equals_ci(cur, "p")) {
          excerpt = txt;
        }
        blocks.push_back(std::move(txt));
      }
      continue;
    }
    push_element_children_reverse(cur, walk);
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


} // namespace scraper
