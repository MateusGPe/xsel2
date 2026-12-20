#pragma once

#include "common/string_utils.hpp"
#include "common/uri_utils.hpp"
#include "scraper/merge.hpp"
#include <absl/strings/match.h>
#include <algorithm>
#include <cctype>
#include <concepts>
#include <jsoncons/json.hpp>
#include <lxml2-query.h>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace scraper::xml_helpers {

[[nodiscard]] inline bool is_element(lxq::NativeNodePtr n) noexcept {
  return n != nullptr && lxq::dom::nodeType(n) == lxq::NodeType::Element;
}

[[nodiscard]] inline bool is_text_or_cdata(lxq::NativeNodePtr n) noexcept {
  if (!n) {
    return false;
  }
  const lxq::NodeType t = lxq::dom::nodeType(n);
  return t == lxq::NodeType::Text || t == lxq::NodeType::CData;
}

[[nodiscard]] inline bool is_document_or_element(lxq::NativeNodePtr n) noexcept {
  if (!n) {
    return false;
  }
  const lxq::NodeType t = lxq::dom::nodeType(n);
  return t == lxq::NodeType::Element || t == lxq::NodeType::Document ||
         t == lxq::NodeType::HtmlDocument;
}

inline bool has_non_whitespace(std::string_view s) noexcept {
  return std::any_of(s.begin(), s.end(), [](char c) {
    return !std::isspace(static_cast<unsigned char>(c));
  });
}

inline bool tag_equals_ci(lxq::NativeNodePtr n, std::string_view target) {
  if (!is_element(n)) {
    return false;
  }
  const std::string_view name = lxq::dom::localName(n);
  return !name.empty() && absl::EqualsIgnoreCase(name, target);
}

inline std::string get_attr_str(lxq::NativeNodePtr n, std::string_view name) {
  if (!is_element(n)) {
    return {};
  }
  return lxq::dom::getAttribute(n, name).value_or(std::string{});
}

inline bool has_attr(lxq::NativeNodePtr n, std::string_view name) {
  return is_element(n) && lxq::dom::hasAttribute(n, name);
}

inline std::string resolve_url_against(std::string_view url,
                                       std::string_view base_url) {
  return xsel::common::resolve_uri(url, base_url);
}

inline std::string maybe_resolve_url(std::string_view url, bool resolve_urls,
                                     std::string_view base_url) {
  if (!resolve_urls || base_url.empty() || url.empty()) {
    return std::string(url);
  }
  return resolve_url_against(url, base_url);
}

inline std::string normalize_header_key(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  bool prev_underscore = true;
  for (unsigned char c : raw) {
    if (std::isalnum(c)) {
      out.push_back(static_cast<char>(std::tolower(c)));
      prev_underscore = false;
    } else if (!prev_underscore) {
      out.push_back('_');
      prev_underscore = true;
    }
  }
  while (!out.empty() && out.back() == '_') {
    out.pop_back();
  }
  return out;
}

inline void set_if_non_empty(jsoncons::json &obj, std::string_view key,
                             std::string_view val) {
  if (!val.empty()) {
    obj.insert_or_assign(key, val);
  }
}

inline void store_step_json(std::string_view key, jsoncons::json &&result,
                            const InsertOptions &opts,
                            std::vector<std::string> &values,
                            jsoncons::json &dict) {
  if (!key.empty()) {
    insert_into_json(dict, key, std::move(result), opts);
    values.clear();
  } else {
    values.push_back(result.to_string());
  }
}

inline void push_element_children_reverse(lxq::NativeNodePtr cur,
                                          std::vector<lxq::NativeNodePtr> &stack) {
  if (!cur) {
    return;
  }
  for (lxq::NativeNodePtr c = lxq::dom::lastChild(cur); c != nullptr;
       c = lxq::dom::prevSibling(c)) {
    if (is_element(c)) {
      stack.push_back(c);
    }
  }
}

inline QueryResult select_css(Node node, const char *css) {
  auto sel = SelectorParser::Create(css);
  if (!sel) {
    return {};
  }
  return sel->MatchAllOrdered(node);
}

inline void add_or_append_json(jsoncons::json &obj, std::string_view key,
                               jsoncons::json val,
                               bool wrap_single_as_array = false) {
  auto it = obj.find(key);
  if (it == obj.object_range().end()) {
    if (wrap_single_as_array) {
      jsoncons::json arr = jsoncons::json::array();
      arr.push_back(std::move(val));
      obj.insert_or_assign(key, std::move(arr));
    } else {
      obj.insert_or_assign(key, std::move(val));
    }
  } else if (it->value().is_array()) {
    it->value().push_back(std::move(val));
  } else {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(2);
    arr.push_back(std::move(it->value()));
    arr.push_back(std::move(val));
    it->value() = std::move(arr);
  }
}

inline std::vector<std::string_view> split_ws_tokens(std::string_view sv) {
  std::vector<std::string_view> tokens;
  size_t i = 0;
  while (i < sv.size()) {
    while (i < sv.size() && xsel::common::is_ascii_ws(sv[i])) {
      ++i;
    }
    const size_t start = i;
    while (i < sv.size() && !xsel::common::is_ascii_ws(sv[i])) {
      ++i;
    }
    if (i > start) {
      tokens.push_back(sv.substr(start, i - start));
    }
  }
  return tokens;
}

// Reject rvalue std::string temporaries so returned views cannot dangle.
template <typename T>
  requires std::same_as<std::remove_cvref_t<T>, std::string> &&
           (!std::is_lvalue_reference_v<T>)
inline std::vector<std::string_view> split_ws_tokens(T &&) = delete;

template <typename ConvertFn>
inline void write_values_to_dict(std::string_view key,
                                 const InsertOptions &opts,
                                 std::vector<std::string> &values,
                                 jsoncons::json &dict, ConvertFn &&convert) {
  if (key.empty() || values.empty()) {
    return;
  }
  if (values.size() == 1) {
    insert_into_json(dict, key, convert(values[0]), opts);
  } else {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(values.size());
    for (const auto &v : values) {
      arr.push_back(convert(v));
    }
    insert_into_json(dict, key, std::move(arr), opts);
  }
  values.clear();
}

} // namespace scraper::xml_helpers
