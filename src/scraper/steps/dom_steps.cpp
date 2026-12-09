#include "common/number_parse.hpp"
#include "scraper/steps/dom_steps.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/regex_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/container/flat_hash_set.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/str_join.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#ifdef LXQ_BACKEND_LIBXML2
#include <libxml/xmlversion.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#endif
#include <memory>
#include <sstream>
#include <stdexcept>

namespace scraper {

namespace {

using xml_helpers::has_non_whitespace;
using xml_helpers::is_document_or_element;
using xml_helpers::is_element;
using xml_helpers::normalize_header_key;
using xml_helpers::push_element_children_reverse;
using xml_helpers::select_css;
using xml_helpers::tag_equals_ci;
using xsel::common::trim_ws;

std::string extract_first_attr(const Node &n,
                               const std::vector<std::string> &attrs) {
  for (const auto &attr : attrs) {
    if (auto val = n.Attribute(attr); val && !val->empty()) {
      return *val;
    }
  }
  return {};
}

std::string extract_node_value_opts(const Node &n, QueryAllStep::Type type,
                                    const std::vector<std::string> &attrs,
                                    bool squish, bool trim) {
  std::string out;
  switch (type) {
  case QueryAllStep::Type::Text:
  case QueryAllStep::Type::AdjacentText:
    out = (squish ? n.TextNormalized() : n.Text()).value_or("");
    break;
  case QueryAllStep::Type::OwnText:
    out = (squish ? n.OwnTextNormalized() : n.OwnText()).value_or("");
    break;
  case QueryAllStep::Type::Attribute:
    out = extract_first_attr(n, attrs);
    if (squish && !out.empty()) {
      out = normalizeHtmlText(out);
    }
    break;
  case QueryAllStep::Type::ElementExists:
  case QueryAllStep::Type::AttributeExists:
    return "true";
  }
  if (trim && !squish && !out.empty()) {
    detail::trim_in_place(out);
  }
  return out;
}

bool handle_query_preamble(std::string_view step_name, Node node,
                           const Selector &selector,
                           QueryAllStep::Type query_type, bool required,
                           std::vector<std::string> &values,
                           ExecutionContext &ctx) {
  ctx.inc(&ExtractionMetrics::selector_attempts);
  if (!node.valid()) {
    ctx.inc(&ExtractionMetrics::selector_misses);
    if (query_type == QueryAllStep::Type::ElementExists ||
        query_type == QueryAllStep::Type::AttributeExists) {
      values.emplace_back("false");
    } else if (required) {
      throw std::runtime_error(std::string(step_name) + "(" +
                               selector.toString() + "): invalid node.");
    }
    return true;
  }
  if (query_type == QueryAllStep::Type::ElementExists) {
    const bool found =
        detail::find_first_match(node.getRaw(), selector) != nullptr;
    if (!found) {
      ctx.inc(&ExtractionMetrics::selector_misses);
    }
    values.emplace_back(found ? "true" : "false");
    return true;
  }
  return false;
}

} // namespace

QueryAllStep::Type parse_query_value_type(std::string_view s) {
  static constexpr std::array<std::pair<std::string_view, QueryAllStep::Type>, 18>
      kMap = {{
          {"Value.Text", QueryAllStep::Type::Text},
          {"Text", QueryAllStep::Type::Text},
          {"text", QueryAllStep::Type::Text},
          {"Value.OwnText", QueryAllStep::Type::OwnText},
          {"OwnText", QueryAllStep::Type::OwnText},
          {"own_text", QueryAllStep::Type::OwnText},
          {"Value.Attribute", QueryAllStep::Type::Attribute},
          {"Attribute", QueryAllStep::Type::Attribute},
          {"attr", QueryAllStep::Type::Attribute},
          {"Value.ElementExists", QueryAllStep::Type::ElementExists},
          {"ElementExists", QueryAllStep::Type::ElementExists},
          {"exists", QueryAllStep::Type::ElementExists},
          {"Value.AttributeExists", QueryAllStep::Type::AttributeExists},
          {"AttributeExists", QueryAllStep::Type::AttributeExists},
          {"attr_exists", QueryAllStep::Type::AttributeExists},
          {"Value.Adjacent", QueryAllStep::Type::AdjacentText},
          {"Adjacent", QueryAllStep::Type::AdjacentText},
          {"adjacent", QueryAllStep::Type::AdjacentText},
      }};
  for (const auto &[name, val] : kMap) {
    if (s == name) {
      return val;
    }
  }
  throw std::runtime_error("Unknown Value type: " + std::string(s));
}

void finalize_field_spec(FieldSpec &spec, bool has_sel, bool has_type,
                         bool has_attr) {
  if (!has_sel) {
    throw std::runtime_error(
        "extract_fields: missing 'sel' in field spec for '" + spec.key + "'");
  }
  if (!has_type && has_attr) {
    spec.type = QueryAllStep::Type::Attribute;
  }
}

namespace detail {

lxq::NativeNodePtr find_first_match(lxq::NativeNodePtr root,
                                    const Selector &sel) {
  if (!root) {
    return nullptr;
  }
  std::vector<lxq::NativeNodePtr> stack;
  stack.reserve(64);
  stack.push_back(root);
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (sel.matches(cur)) {
      return cur;
    }
    if (xml_helpers::is_document_or_element(cur)) {
      push_element_children_reverse(cur, stack);
    }
  }
  return nullptr;
}

} // namespace detail

QueryAllStep::QueryAllStep(std::string_view sel, Type type,
                           std::vector<std::string> attrs, bool squish,
                           bool required)
    : selector_(SelectorParser::Create(std::string(sel))),
      query_type_(type),
      attrs_(std::move(attrs)),
      squish_(squish),
      required_(required) {
  if (!selector_) {
    throw std::runtime_error("find_all: failed to parse CSS selector: " +
                             std::string(sel));
  }
}

QueryResult QueryAllStep::select_nodes(Node node) const {
  if (!node.valid()) {
    return QueryResult(QueryResult::NodeSet{});
  }
  return (query_type_ == Type::AdjacentText)
             ? node.NextSiblings().Find(selector_)
             : QueryResult(node).Find(selector_);
}

void QueryAllStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void QueryAllStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &, ExecutionContext &ctx) {
  if (handle_query_preamble("find_all", node, *selector_, query_type_,
                            required_, values, ctx)) {
    return;
  }

  QueryResult selected = select_nodes(node);
  if (selected.size() == 0) {
    ctx.inc(&ExtractionMetrics::selector_misses);
    if (query_type_ == Type::AttributeExists) {
      values.emplace_back("false");
      return;
    }
    if (!required_) {
      return;
    }
    throw std::runtime_error("find_all(" + selector_->toString() +
                             "): no match.");
  }

  bool extracted_any = false;
  for (const auto &n : selected) {
    if (!n.valid()) {
      continue;
    }
    if (query_type_ == Type::AttributeExists) {
      const bool has_attr = std::any_of(
          attrs_.begin(), attrs_.end(),
          [&](const std::string &attr) { return n.HasAttribute(attr); });
      values.emplace_back(has_attr ? "true" : "false");
      extracted_any = true;
      continue;
    }
    std::string val =
        extract_node_value_opts(n, query_type_, attrs_, squish_, false);
    if (!val.empty()) {
      values.push_back(std::move(val));
      extracted_any = true;
    }
  }

  if (!extracted_any) {
    ctx.inc(&ExtractionMetrics::selector_misses);
    if (required_ && query_type_ != Type::AttributeExists) {
      throw std::runtime_error("find_all(" + selector_->toString() +
                               "): no match.");
    }
  }
}

FindFirstStep::FindFirstStep(std::string_view sel, QueryAllStep::Type type,
                             std::vector<std::string> attrs, bool squish,
                             bool required)
    : selector_(SelectorParser::Create(std::string(sel))),
      query_type_(type),
      attrs_(std::move(attrs)),
      squish_(squish),
      required_(required) {
  if (!selector_) {
    throw std::runtime_error("find: failed to parse CSS selector: " +
                             std::string(sel));
  }
}

void FindFirstStep::apply(Node node, std::vector<std::string> &values,
                          jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void FindFirstStep::apply(Node node, std::vector<std::string> &values,
                          jsoncons::json &, ExecutionContext &ctx) {
  if (handle_query_preamble("find", node, *selector_, query_type_, required_,
                            values, ctx)) {
    return;
  }

  if (query_type_ == QueryAllStep::Type::AdjacentText) {
    QueryResult selected = node.NextSiblings().Find(selector_);
    for (const auto &n : selected) {
      if (!n.valid()) {
        continue;
      }
      std::string val =
          extract_node_value_opts(n, query_type_, attrs_, squish_, false);
      if (!val.empty()) {
        values.push_back(std::move(val));
        return;
      }
    }
    ctx.inc(&ExtractionMetrics::selector_misses);
    if (required_) {
      throw std::runtime_error("find(" + selector_->toString() +
                               "): no match.");
    }
    return;
  }

  // Zero-alloc pre-order traversal stopping on the first match yielding a
  // value (or matching attribute for Attribute/AttributeExists).
  std::vector<lxq::NativeNodePtr> stack;
  stack.reserve(64);
  stack.push_back(node.getRaw());
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (selector_->matches(cur)) {
      Node n(cur);
      if (query_type_ == QueryAllStep::Type::AttributeExists) {
        for (const auto &attr : attrs_) {
          if (n.HasAttribute(attr)) {
            values.emplace_back("true");
            return;
          }
        }
      } else {
        std::string val =
            extract_node_value_opts(n, query_type_, attrs_, squish_, false);
        if (!val.empty()) {
          values.push_back(std::move(val));
          return;
        }
      }
    }
    if (is_document_or_element(cur)) {
      push_element_children_reverse(cur, stack);
    }
  }

  ctx.inc(&ExtractionMetrics::selector_misses);
  if (query_type_ == QueryAllStep::Type::AttributeExists) {
    values.emplace_back("false");
  } else if (required_) {
    throw std::runtime_error("find(" + selector_->toString() +
                             "): no match.");
  }
}

ExtractFieldsStep::ExtractFieldsStep(std::vector<FieldSpec> specs,
                                     InsertOptions opts)
    : specs_(std::move(specs)), opts_(opts) {
  for (auto &spec : specs_) {
    spec.selector = SelectorParser::Create(spec.selector_str);
    if (!spec.selector) {
      throw std::runtime_error(
          "extract_fields: failed to parse CSS selector for '" + spec.key +
          "': " + spec.selector_str);
    }
  }
}

void ExtractFieldsStep::apply(Node node, std::vector<std::string> &values,
                              jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void ExtractFieldsStep::apply(Node node, std::vector<std::string> &,
                              jsoncons::json &dict, ExecutionContext &ctx) {
  if (specs_.empty()) {
    return;
  }
  const size_t n_fields = specs_.size();
  ctx.inc(&ExtractionMetrics::selector_attempts, n_fields);
  if (!node.valid()) {
    ctx.inc(&ExtractionMetrics::selector_misses, n_fields);
    return;
  }
  std::vector<std::vector<std::string>> collected(n_fields);
  std::vector<bool> exists_matched(n_fields, false);
  std::vector<size_t> active_tree_fields;
  std::vector<size_t> adjacent_fields;
  active_tree_fields.reserve(n_fields);

  for (size_t i = 0; i < n_fields; ++i) {
    if (specs_[i].type == QueryAllStep::Type::AdjacentText) {
      adjacent_fields.push_back(i);
    } else {
      active_tree_fields.push_back(i);
    }
  }

  if (!active_tree_fields.empty()) {
    std::vector<lxq::NativeNodePtr> stack;
    stack.reserve(64);
    stack.push_back(node.getRaw());

    while (!stack.empty() && !active_tree_fields.empty()) {
      lxq::NativeNodePtr cur = stack.back();
      stack.pop_back();

      for (size_t pos = 0; pos < active_tree_fields.size();) {
        const size_t idx = active_tree_fields[pos];
        const FieldSpec &spec = specs_[idx];
        bool done = false;

        if (spec.selector->matches(cur)) {
          Node cur_node(cur);
          if (spec.type == QueryAllStep::Type::ElementExists) {
            exists_matched[idx] = true;
            done = true;
          } else if (spec.type == QueryAllStep::Type::AttributeExists) {
            for (const auto &attr : spec.attrs) {
              if (cur_node.HasAttribute(attr)) {
                exists_matched[idx] = true;
                done = true;
                break;
              }
            }
          } else {
            std::string val = extract_node_value_opts(
                cur_node, spec.type, spec.attrs, spec.squish, spec.trim);
            if (has_non_whitespace(val)) {
              collected[idx].push_back(std::move(val));
              if (spec.first_only) {
                done = true;
              }
            }
          }
        }

        if (done) {
          active_tree_fields[pos] = active_tree_fields.back();
          active_tree_fields.pop_back();
        } else {
          ++pos;
        }
      }

      if (is_document_or_element(cur)) {
        push_element_children_reverse(cur, stack);
      }
    }
  }

  for (size_t idx : adjacent_fields) {
    const FieldSpec &spec = specs_[idx];
    QueryResult selected = node.NextSiblings().Find(spec.selector);
    for (const auto &m : selected) {
      if (!m.valid()) {
        continue;
      }
      std::string val = extract_node_value_opts(m, spec.type, spec.attrs,
                                                spec.squish, spec.trim);
      if (has_non_whitespace(val)) {
        collected[idx].push_back(std::move(val));
        if (spec.first_only) {
          break;
        }
      }
    }
  }

  for (size_t i = 0; i < n_fields; ++i) {
    const FieldSpec &spec = specs_[i];
    if (spec.type == QueryAllStep::Type::ElementExists ||
        spec.type == QueryAllStep::Type::AttributeExists) {
      if (!exists_matched[i]) {
        ctx.inc(&ExtractionMetrics::selector_misses);
      }
      jsoncons::json jval =
          spec.cast_explicit
              ? coerce_string_to_json(exists_matched[i] ? "true" : "false",
                                      spec.cast)
              : jsoncons::json(exists_matched[i]);
      insert_into_json(dict, spec.key, std::move(jval), opts_);
      continue;
    }

    auto &vals = collected[i];
    if (vals.empty()) {
      ctx.inc(&ExtractionMetrics::selector_misses);
      if (spec.default_val.has_value()) {
        insert_into_json(dict, spec.key, jsoncons::json(*spec.default_val),
                         opts_);
      }
      continue;
    }

    if (spec.join_delim.has_value()) {
      std::string joined = absl::StrJoin(vals, *spec.join_delim);
      insert_into_json(dict, spec.key, coerce_string_to_json(joined, spec.cast),
                       opts_);
    } else if (vals.size() == 1) {
      insert_into_json(dict, spec.key,
                       coerce_string_to_json(vals[0], spec.cast), opts_);
    } else {
      jsoncons::json arr = jsoncons::json::array();
      for (const auto &v : vals) {
        arr.push_back(coerce_string_to_json(v, spec.cast));
      }
      insert_into_json(dict, spec.key, std::move(arr), opts_);
    }
  }
}

void TextStep::apply(Node node, std::vector<std::string> &values,
                     jsoncons::json &) {
  if (node.valid()) {
    values.push_back(
        (use_own_text_ ? node.OwnText() : node.Text()).value_or(""));
  } else {
    values.emplace_back("");
  }
}

void AttrStep::apply(Node node, std::vector<std::string> &values,
                     jsoncons::json &) {
  if (!node.valid() || attr_names_.empty()) {
    values.emplace_back("");
    return;
  }
  if (attr_names_.size() == 1) {
    values.push_back(node.Attribute(attr_names_[0]).value_or(""));
    return;
  }
  values.push_back(extract_first_attr(node, attr_names_));
}

void SetStep::apply(Node, std::vector<std::string> &values,
                    jsoncons::json &dict) {
  std::vector<std::string> cleaned;
  cleaned.reserve(values.size());
  for (auto &v : values) {
    if (opts_.allow_empty || has_non_whitespace(v)) {
      cleaned.push_back(std::move(v));
    }
  }

  if (cleaned.size() == 1) {
    insert_into_json(dict, key_name_,
                     coerce_string_to_json(cleaned[0], value_type_), opts_);
  } else if (cleaned.size() > 1) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &v : cleaned) {
      arr.push_back(coerce_string_to_json(v, value_type_));
    }
    insert_into_json(dict, key_name_, std::move(arr), opts_);
  }
  values.clear();
}

void AppendToStep::apply(Node, std::vector<std::string> &values,
                         jsoncons::json &dict) {
  jsoncons::json arr = jsoncons::json::array();
  for (auto &v : values) {
    if (allow_empty_ || has_non_whitespace(v)) {
      arr.push_back(std::move(v));
    }
  }
  if (!arr.empty()) {
    InsertOptions opts;
    opts.mode = InsertMode::AppendToList;
    opts.allow_empty = allow_empty_;
    insert_into_json(dict, key_name_, std::move(arr), opts);
  }
  values.clear();
}

void HtmlStep::apply(Node node, std::vector<std::string> &values,
                     jsoncons::json &) {
  if (!node.valid()) {
    return;
  }
  values.push_back(
      (outer_ ? node.OuterHtml() : node.InnerHtml()).value_or(std::string{}));
}

void TagNameStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &) {
  if (node.valid()) {
    if (auto tag = node.TagName()) {
      values.push_back(std::move(*tag));
    }
  }
}

void ClassesStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &) {
  if (node.valid()) {
    for (auto &cls : node.Classes()) {
      values.push_back(std::move(cls));
    }
  }
}

void AttrsStep::apply(Node node, std::vector<std::string> &,
                      jsoncons::json &dict) {
  if (!node.valid()) {
    return;
  }
  for (const auto &[k, v] : node.Attributes()) {
    if (data_only_ && !k.starts_with("data-")) {
      continue;
    }
    insert_into_json(dict, k, jsoncons::json(v), opts_);
  }
}

void SortValuesStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &) {
  if (values.size() < 2) {
    return;
  }
  if (numeric_) {
    auto parse_num = [](std::string_view s, double &out) -> bool {
      const std::string_view trimmed = absl::StripAsciiWhitespace(s);
      return xsel::common::parse_double(trimmed, out);
    };
    std::stable_sort(
        values.begin(), values.end(),
        [this, &parse_num](const std::string &a, const std::string &b) {
          double da = 0.0, db = 0.0;
          const bool ok_a = parse_num(a, da);
          const bool ok_b = parse_num(b, db);
          if (ok_a && ok_b) {
            return ascending_ ? (da < db) : (da > db);
          }
          if (ok_a != ok_b) {
            return ok_a;
          }
          return ascending_ ? (a < b) : (a > b);
        });
  } else {
    std::sort(values.begin(), values.end(),
              [this](const std::string &a, const std::string &b) {
                return ascending_ ? (a < b) : (a > b);
              });
  }
}

void ReverseValuesStep::apply(Node, std::vector<std::string> &values,
                              jsoncons::json &) {
  std::reverse(values.begin(), values.end());
}

void CountValuesStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  insert_into_json(
      dict, dict_key_,
      jsoncons::json(static_cast<int64_t>(values.size())), opts_);
  values.clear();
}

SliceSelectionStep::SliceSelectionStep(Mode mode, size_t n, size_t m)
    : mode_(mode), n_param_(n), m_param_(m) {
  if (mode_ == Mode::Range && n_param_ > m_param_) {
    throw std::runtime_error(
        "slice: range start cannot be greater than range end.");
  }
}

void SliceSelectionStep::apply(Node, std::vector<std::string> &values,
                               jsoncons::json &) {
  if (values.empty())
    return;

  std::vector<std::string> out;
  const size_t sz = values.size();
  switch (mode_) {
  case Mode::First:
    out.reserve(std::min(n_param_, sz));
    for (size_t i = 0; i < n_param_ && i < sz; ++i) {
      out.push_back(std::move(values[i]));
    }
    break;
  case Mode::Last:
    out.reserve(std::min(n_param_, sz));
    for (size_t i = 0; i < n_param_ && i < sz; ++i) {
      out.push_back(std::move(values[sz - 1 - i]));
    }
    std::reverse(out.begin(), out.end());
    break;
  case Mode::Nth:
    if (n_param_ < sz) {
      out.push_back(std::move(values[n_param_]));
    }
    break;
  case Mode::Range:
    if (n_param_ < sz) {
      const size_t end_idx = std::min(m_param_, sz - 1);
      out.reserve(end_idx >= n_param_ ? end_idx - n_param_ + 1 : 0);
      for (size_t i = n_param_; i <= end_idx; ++i) {
        out.push_back(std::move(values[i]));
      }
    }
    break;
  }
  values = std::move(out);
}

void UniqueStep::apply(Node, std::vector<std::string> &values,
                       jsoncons::json &) {
  if (values.empty())
    return;
  if (preserve_order_) {
    std::vector<std::string> out;
    out.reserve(values.size());
    absl::flat_hash_set<std::string> seen;
    seen.reserve(values.size());
    for (auto &v : values) {
      if (seen.insert(v).second) {
        out.push_back(std::move(v));
      }
    }
    values = std::move(out);
  } else {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
  }
}

void DefaultIfEmptyStep::apply(Node, std::vector<std::string> &values,
                               jsoncons::json &) {
  values.erase(std::remove_if(values.begin(), values.end(),
                              [](const std::string &s) {
                                return !has_non_whitespace(s);
                              }),
               values.end());
  if (values.empty()) {
    values.push_back(default_value_);
  }
}

void DebugPrintStep::apply(Node node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  out_ << "--- " << prefix_ << " ---\n";
  out_ << "Values (" << values.size() << "):\n";
  for (size_t i = 0; i < values.size(); ++i) {
    out_ << "  [" << i << "]: " << std::quoted(values[i]) << '\n';
  }
  if (print_dict_) {
    out_ << "Dict:\n" << jsoncons::pretty_print(dict) << '\n';
  }
  if (print_node_ && node.valid()) {
    out_ << "Current Node Text: "
         << std::quoted(node.Text().value_or("<no text>")) << '\n';
    out_ << "Current Node OwnText: "
         << std::quoted(node.OwnText().value_or("<no own text>")) << '\n';
  }
  out_ << "--- END " << prefix_ << " ---" << std::endl;
}

namespace {

#ifdef LXQ_BACKEND_LIBXML2
#if LIBXML_VERSION >= 21200
void silent_xpath_error(void *, const xmlError *) noexcept {}
#else
void silent_xpath_error(void *, xmlErrorPtr) noexcept {}
#endif
#endif

int parse_colspan(lxq::NativeNodePtr cell) {
  auto attr = lxq::dom::getAttribute(cell, "colspan");
  if (!attr || attr->empty()) {
    return 1;
  }
  int val = 1;
  auto [ptr, ec] = std::from_chars(attr->data(), attr->data() + attr->size(), val);
  if (ec != std::errc() || val < 1) {
    return 1;
  }
  return std::min(val, 64);
}

constexpr int kMaxTableDepth = 64;

void collect_table_rows(lxq::NativeNodePtr root,
                        std::vector<std::vector<std::string>> &rows,
                        bool trim_cells, int depth = 0) {
  if (!root || depth > kMaxTableDepth) {
    return;
  }
  for (lxq::NativeNodePtr cur = lxq::dom::firstChild(root); cur;
       cur = lxq::dom::nextSibling(cur)) {
    if (!is_element(cur)) {
      continue;
    }
    if (tag_equals_ci(cur, "thead") || tag_equals_ci(cur, "tbody") ||
        tag_equals_ci(cur, "tfoot")) {
      collect_table_rows(cur, rows, trim_cells, depth + 1);
    } else if (tag_equals_ci(cur, "tr")) {
      std::vector<std::string> row;
      for (lxq::NativeNodePtr cell = lxq::dom::firstChild(cur); cell;
           cell = lxq::dom::nextSibling(cell)) {
        if (tag_equals_ci(cell, "th") || tag_equals_ci(cell, "td")) {
          std::string text = lxq::dom::nodeContent(cell);
          if (trim_cells) {
            text = trim_ws(text);
          }
          const int span = parse_colspan(cell);
          for (int s = 0; s < span; ++s) {
            row.push_back(s == 0 ? text : "");
          }
        }
      }
      if (!row.empty()) {
        rows.push_back(std::move(row));
      }
    }
  }
}

#ifdef XSEL_USE_XPATH3
/// Converts an XPath 3.1 XdmItem (node, atomic, or nested array) into string
/// values; throws XPathTypeException on map or function items.
void append_xdm_item(const lxml2::xpath::XdmItem &item,
                     std::string_view attr_name,
                     std::vector<std::string> &values) {
  if (item.isNode()) {
    const auto &nh = item.asNode();
    if (!attr_name.empty()) {
      if (nh.isElement()) {
        if (auto attr_val = Node(nh.node).Attribute(attr_name)) {
          values.push_back(std::move(*attr_val));
        }
      }
    } else {
      values.push_back(nh.stringValue());
    }
    return;
  }
  if (item.isAtomic()) {
    values.push_back(item.asAtomic().asString());
    return;
  }
  if (item.isArray()) {
    for (const auto &member : item.asArray()->members()) {
      for (const auto &sub : member.items()) {
        append_xdm_item(sub, attr_name, values);
      }
    }
    return;
  }
  throw lxml2::XPathTypeException(
      "xpath: cannot extract string value from map or function item",
      "FOTY0014");
}

void eval_xpath3_into(Node node, const lxml2::xpath::XPathExprPtr &compiled,
                      std::string_view attr_name,
                      std::vector<std::string> &values, ExecutionContext &ctx) {
  if (!compiled) {
    return;
  }
  if (!node.valid()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }
  const size_t before_size = values.size();
  try {
    const lxml2::xpath::XdmValue result = node.EvaluateXPath(compiled);
    for (const auto &item : result.items()) {
      append_xdm_item(item, attr_name, values);
    }
  } catch (...) {
    ctx.inc(&ExtractionMetrics::xpath_errors);
    throw;
  }
  if (values.size() == before_size) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
  }
}
#endif

} // namespace

void XPathStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void XPathStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &, ExecutionContext &ctx) {
  if (expr_.empty()) {
    return;
  }
  ctx.inc(&ExtractionMetrics::xpath_attempts);
#ifdef LXQ_BACKEND_LIBXML2
  if (!node.valid()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }
  xmlNodePtr raw = node.getRaw();
  if (!raw || !raw->doc) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }

  std::unique_ptr<xmlXPathContext, decltype(&xmlXPathFreeContext)> xpath_ctx(
      xmlXPathNewContext(raw->doc), &xmlXPathFreeContext);
  if (!xpath_ctx) {
    ctx.inc(&ExtractionMetrics::xpath_errors);
    throw std::runtime_error("xpath: failed to create XPath context");
  }
  xpath_ctx->node = raw;
  xpath_ctx->error = &silent_xpath_error;

  std::unique_ptr<xmlXPathObject, decltype(&xmlXPathFreeObject)> obj(
      xmlXPathEvalExpression(reinterpret_cast<const xmlChar *>(expr_.c_str()),
                             xpath_ctx.get()),
      &xmlXPathFreeObject);
  if (!obj) {
    ctx.inc(&ExtractionMetrics::xpath_errors);
    throw std::runtime_error("xpath: invalid expression '" + expr_ + "'");
  }

  const size_t before_size = values.size();
  switch (obj->type) {
  case XPATH_NODESET:
    if (obj->nodesetval) {
      for (int i = 0; i < obj->nodesetval->nodeNr; ++i) {
        xmlNodePtr n = obj->nodesetval->nodeTab[i];
        if (!n) {
          continue;
        }
        if (n->type == XML_NAMESPACE_DECL) {
          if (attr_name_.empty()) {
            auto *ns = reinterpret_cast<xmlNsPtr>(n);
            values.emplace_back(
                ns->href ? reinterpret_cast<const char *>(ns->href) : "");
          }
          continue;
        }
        if (!attr_name_.empty()) {
          if (is_element(n)) {
            if (auto prop = lxq::dom::getAttribute(n, attr_name_)) {
              values.push_back(std::move(*prop));
            }
          }
        } else {
          values.push_back(lxq::dom::nodeContent(n));
        }
      }
    }
    break;
  case XPATH_STRING:
    if (obj->stringval) {
      values.emplace_back(reinterpret_cast<const char *>(obj->stringval));
    }
    break;
  case XPATH_NUMBER: {
    std::ostringstream oss;
    oss << obj->floatval;
    values.push_back(oss.str());
    break;
  }
  case XPATH_BOOLEAN:
    values.emplace_back(obj->boolval ? "true" : "false");
    break;
  default:
    break;
  }
  if (values.size() == before_size) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
  }
#else
#ifdef XSEL_USE_XPATH3
  lxml2::xpath::XPathExprPtr compiled;
  try {
    compiled = lxml2::xpath::XPathParser::Create(expr_);
  } catch (...) {
    ctx.inc(&ExtractionMetrics::xpath_errors);
    throw;
  }
  eval_xpath3_into(node, compiled, attr_name_, values, ctx);
#else
  ctx.inc(&ExtractionMetrics::xpath_errors);
  throw std::runtime_error(
      "xpath: XPathStep on LEXBOR backend requires XSEL_USE_XPATH3=ON");
#endif
#endif
}

#ifdef XSEL_USE_XPATH3
XPath3Step::XPath3Step(std::string_view expr, std::string_view attr)
    : expr_(expr), attr_name_(attr) {
  if (!expr_.empty()) {
    compiled_expr_ = lxml2::xpath::XPathParser::Create(expr_);
  }
}

void XPath3Step::apply(Node node, std::vector<std::string> &values,
                       jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void XPath3Step::apply(Node node, std::vector<std::string> &values,
                       jsoncons::json &, ExecutionContext &ctx) {
  if (expr_.empty() || !compiled_expr_) {
    return;
  }
  ctx.inc(&ExtractionMetrics::xpath_attempts);
  eval_xpath3_into(node, compiled_expr_, attr_name_, values, ctx);
}
#endif

void TableStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  if (!node.valid()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  lxq::NativeNodePtr table_raw = node.getRaw();
  if (!tag_equals_ci(table_raw, "table")) {
    auto found = select_css(node, "table");
    if (found.empty() || !found.front()) {
      if (!key_.empty()) {
        values.clear();
      }
      return;
    }
    table_raw = found.front()->getRaw();
  }
  if (!table_raw) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  std::vector<std::vector<std::string>> rows;
  collect_table_rows(table_raw, rows, trim_cells_);

  jsoncons::json result = jsoncons::json::array();
  if (header_ && !rows.empty()) {
    std::vector<std::string> headers = rows.front();
    absl::flat_hash_set<std::string> seen;
    for (size_t c = 0; c < headers.size(); ++c) {
      std::string h =
          normalize_headers_ ? normalize_header_key(headers[c]) : headers[c];
      if (h.empty()) {
        h = "col_" + std::to_string(c);
      }
      std::string unique_h = h;
      int suffix = 1;
      while (seen.contains(unique_h)) {
        unique_h = h + "_" + std::to_string(++suffix);
      }
      seen.insert(unique_h);
      headers[c] = std::move(unique_h);
    }

    for (size_t r = 1; r < rows.size(); ++r) {
      jsoncons::json obj = jsoncons::json::object();
      for (size_t c = 0; c < headers.size(); ++c) {
        obj.insert_or_assign(headers[c],
                             c < rows[r].size() ? rows[r][c] : std::string{});
      }
      result.push_back(std::move(obj));
    }
  } else {
    for (const auto &row : rows) {
      jsoncons::json arr = jsoncons::json::array();
      for (const auto &cell : row) {
        arr.push_back(cell);
      }
      result.push_back(std::move(arr));
    }
  }

  xml_helpers::store_step_json(key_, std::move(result), opts_, values, dict);
}

void ExtractMetaStep::apply(Node node, std::vector<std::string> &,
                            jsoncons::json &dict) {
  if (!node.valid()) {
    return;
  }

  jsoncons::json meta = jsoncons::json::object();

  auto titles = select_css(node, "title");
  if (!titles.empty() && titles.front()) {
    if (auto t = titles.front()->Text()) {
      std::string trimmed = trim_ws(*t);
      if (!trimmed.empty()) {
        meta.insert_or_assign("title", std::move(trimmed));
      }
    }
  }

  for (const auto &link_node : select_css(node, "link[rel][href]")) {
    auto rel = link_node.Attribute("rel");
    auto href = link_node.Attribute("href");
    if (rel && href && absl::EqualsIgnoreCase(trim_ws(*rel), "canonical")) {
      meta.insert_or_assign("canonical", trim_ws(*href));
      break;
    }
  }

  for (const auto &m : select_css(node, "meta")) {
    auto content = m.Attribute("content");
    if (!content) {
      continue;
    }
    std::optional<std::string> meta_key = m.Attribute("name");
    if (!meta_key || meta_key->empty()) {
      meta_key = m.Attribute("property");
    }
    if (!meta_key || meta_key->empty()) {
      meta_key = m.Attribute("http-equiv");
    }
    if (!meta_key || meta_key->empty()) {
      continue;
    }
    if (!meta.contains(*meta_key)) {
      meta.insert_or_assign(*meta_key, trim_ws(*content));
    }
  }

  if (include_json_ld_) {
    jsoncons::json ld_array = jsoncons::json::array();
    absl::flat_hash_map<std::string, std::vector<jsoncons::json>> ld_by_type;

    auto index_ld_node = [&](auto &self, const jsoncons::json &item,
                             int depth) -> void {
      if (depth > 32) {
        return;
      }
      if (item.is_array()) {
        for (const auto &el : item.array_range()) {
          self(self, el, depth + 1);
        }
        return;
      }
      if (!item.is_object()) {
        return;
      }
      if (item.contains("@type")) {
        const auto &t = item.at("@type");
        if (t.is_string()) {
          ld_by_type[t.as_string()].push_back(item);
        } else if (t.is_array()) {
          for (const auto &t_el : t.array_range()) {
            if (t_el.is_string()) {
              ld_by_type[t_el.as_string()].push_back(item);
            }
          }
        }
      }
      if (item.contains("@graph")) {
        self(self, item.at("@graph"), depth + 1);
      }
    };

    for (const auto &script :
         select_css(node, "script[type=\"application/ld+json\"]")) {
      if (auto text = script.Text()) {
        std::string trimmed = trim_ws(*text);
        if (trimmed.empty()) {
          continue;
        }
        try {
          jsoncons::json parsed = jsoncons::json::parse(trimmed);
          if (index_json_ld_) {
            index_ld_node(index_ld_node, parsed, 0);
          }
          ld_array.push_back(std::move(parsed));
        } catch (const std::exception &) {
          // Skip malformed JSON-LD blocks gracefully.
        }
      }
    }
    if (!ld_array.empty()) {
      meta.insert_or_assign("json_ld", std::move(ld_array));
    }
    if (index_json_ld_ && !ld_by_type.empty()) {
      jsoncons::json by_type_obj = jsoncons::json::object();
      for (auto &[type_name, items] : ld_by_type) {
        if (items.size() == 1) {
          by_type_obj.insert_or_assign(type_name, std::move(items[0]));
        } else {
          jsoncons::json arr = jsoncons::json::array();
          for (auto &it : items) {
            arr.push_back(std::move(it));
          }
          by_type_obj.insert_or_assign(type_name, std::move(arr));
        }
      }
      meta.insert_or_assign("json_ld_by_type", std::move(by_type_obj));
    }
  }

  if (absl::EqualsIgnoreCase(format_, "spec") ||
      absl::EqualsIgnoreCase(format_, "common")) {
    metadata_detail::RawMetaInput raw_in;
    if (meta.contains("title") && meta["title"].is_string()) {
      raw_in.title = meta["title"].as_string();
    }
    if (meta.contains("json_ld")) {
      raw_in.json_ld = meta["json_ld"];
    }
    if (meta.contains("json_ld_by_type")) {
      raw_in.json_ld_by_type = meta["json_ld_by_type"];
    }

    auto html_els = select_css(node, "html");
    if (!html_els.empty() && html_els.front()) {
      if (auto l = html_els.front()->Attribute("lang")) {
        raw_in.lang = trim_ws(*l);
      }
      if (auto d = html_els.front()->Attribute("dir")) {
        raw_in.dir = trim_ws(*d);
      }
    }
    auto base_els = select_css(node, "base[href]");
    if (!base_els.empty() && base_els.front()) {
      if (auto bh = base_els.front()->Attribute("href")) {
        raw_in.base_href = trim_ws(*bh);
      }
    }
    for (const auto &m : select_css(node, "meta")) {
      if (auto cs = m.Attribute("charset")) {
        if (raw_in.charset.empty()) {
          raw_in.charset = absl::AsciiStrToLower(trim_ws(*cs));
        }
        continue;
      }
      auto content = m.Attribute("content");
      if (!content) {
        continue;
      }
      std::optional<std::string> mk = m.Attribute("name");
      if (!mk || mk->empty()) mk = m.Attribute("property");
      if (!mk || mk->empty()) mk = m.Attribute("http-equiv");
      if (!mk || mk->empty()) continue;
      raw_in.meta_tags.emplace_back(*mk, trim_ws(*content));
    }

    std::string effective_base =
        !base_url_.empty() ? base_url_ : raw_in.base_href;
    for (const auto &lk : select_css(node, "link[rel][href]")) {
      auto rel = lk.Attribute("rel");
      auto href = lk.Attribute("href");
      if (!rel || !href) continue;
      std::string h = trim_ws(*href);
      if (h.empty()) continue;
      if (resolve_urls_ && !effective_base.empty()) {
        h = xml_helpers::resolve_url_against(h, effective_base);
      }
      jsoncons::json lobj = jsoncons::json::object();
      lobj.insert_or_assign("href", std::move(h));
      jsoncons::json rarr = jsoncons::json::array();
      std::string rel_s = *rel;
      size_t p = 0;
      while (p < rel_s.size()) {
        while (p < rel_s.size() && std::isspace(static_cast<unsigned char>(rel_s[p]))) ++p;
        size_t s = p;
        while (p < rel_s.size() && !std::isspace(static_cast<unsigned char>(rel_s[p]))) ++p;
        if (p > s) rarr.push_back(absl::AsciiStrToLower(rel_s.substr(s, p - s)));
      }
      lobj.insert_or_assign("rels", std::move(rarr));
      if (auto t = lk.Attribute("type")) lobj.insert_or_assign("type", trim_ws(*t));
      if (auto hl = lk.Attribute("hreflang")) lobj.insert_or_assign("hreflang", trim_ws(*hl));
      if (auto ti = lk.Attribute("title")) lobj.insert_or_assign("title", trim_ws(*ti));
      raw_in.links_list.push_back(std::move(lobj));
    }

    meta = metadata_detail::build_spec_meta(raw_in, resolve_urls_, effective_base);
    if (absl::EqualsIgnoreCase(format_, "common")) {
      meta = metadata_detail::spec_meta_to_common(meta);
    }
  }

  if (!key_.empty()) {
    insert_into_json(dict, key_, std::move(meta), opts_);
  } else {
    for (const auto &kv : meta.object_range()) {
      insert_into_json(dict, kv.key(), jsoncons::json(kv.value()), opts_);
    }
  }
}

// ── Phase 2: SubExtractStep / ConditionalStep / GuardStep ────────────────────

void SubExtractStep::apply(Node node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  ExecutionContext local_ctx;
  apply(node, values, dict, local_ctx);
}

void SubExtractStep::apply(Node node, std::vector<std::string> &,
                           jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid() || !sub_extractor_) {
    return;
  }
  QueryResult sub_sel(node);
  ExtractionOptions opts;
  opts.inherit_from(ctx);
  opts.aborted = &ctx.abort_scraper;
  sub_extractor_->extract(sub_sel, dict, "each", std::cerr, opts);
}

std::shared_ptr<ConditionalStep>
ConditionalStep::make_exists(std::string_view sel, bool negate,
                             std::vector<std::shared_ptr<Step>> steps) {
  SelectorPtr parsed = SelectorParser::Create(std::string(sel));
  if (!parsed) {
    throw std::runtime_error(
        std::string(negate ? "unless_exists" : "when_exists") +
        ": failed to parse CSS selector: " + std::string(sel));
  }
  return std::shared_ptr<ConditionalStep>(
      new ConditionalStep(Kind::Exists, std::move(parsed), nullptr, negate,
                          std::move(steps)));
}

std::shared_ptr<ConditionalStep>
ConditionalStep::make_match(std::string_view pattern, bool negate,
                            const std::optional<std::string> &flags,
                            std::vector<std::shared_ptr<Step>> steps) {
  auto re = std::make_shared<re2::RE2>(std::string(pattern),
                                       detail::get_re2_options(flags));
  if (!re->ok()) {
    throw std::invalid_argument("when_match: invalid regex '" +
                                std::string(pattern) + "': " + re->error());
  }
  return std::shared_ptr<ConditionalStep>(
      new ConditionalStep(Kind::Match, nullptr, std::move(re), negate,
                          std::move(steps)));
}

void ConditionalStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  ExecutionContext local_ctx;
  apply(node, values, dict, local_ctx);
}

void ConditionalStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict, ExecutionContext &ctx) {
  bool ok = false;
  if (kind_ == Kind::Exists) {
    ctx.inc(&ExtractionMetrics::selector_attempts);
    const bool found =
        node.valid() &&
        detail::find_first_match(node.getRaw(), *selector_) != nullptr;
    if (!found) {
      ctx.inc(&ExtractionMetrics::selector_misses);
    }
    ok = negate_ ? !found : found;
  } else {
    bool matched = false;
    for (const auto &v : values) {
      if (re2::RE2::PartialMatch(v, *regex_)) {
        matched = true;
        break;
      }
    }
    ok = negate_ ? !matched : matched;
  }

  if (!ok) {
    return;
  }

  for (const auto &step : steps_) {
    if (!step) {
      continue;
    }
    step->apply(node, values, dict, ctx);
    if (ctx.skip_item || ctx.abort_scraper) {
      break;
    }
  }
}

std::shared_ptr<GuardStep>
GuardStep::make_skip_if_exists(std::string_view sel) {
  SelectorPtr parsed = SelectorParser::Create(std::string(sel));
  if (!parsed) {
    throw std::runtime_error(
        "skip_if_exists: failed to parse CSS selector: " + std::string(sel));
  }
  return std::shared_ptr<GuardStep>(
      new GuardStep(Mode::SkipIfExists, std::move(parsed), "", ""));
}

std::shared_ptr<GuardStep> GuardStep::make_skip_if_empty() {
  return std::shared_ptr<GuardStep>(
      new GuardStep(Mode::SkipIfEmpty, nullptr, "", ""));
}

std::shared_ptr<GuardStep>
GuardStep::make_abort_if_exists(std::string_view sel, std::string_view key,
                                std::string_view reason) {
  SelectorPtr parsed = SelectorParser::Create(std::string(sel));
  if (!parsed) {
    throw std::runtime_error(
        "abort_if_exists: failed to parse CSS selector: " + std::string(sel));
  }
  return std::shared_ptr<GuardStep>(
      new GuardStep(Mode::AbortIfExists, std::move(parsed), key, reason));
}

void GuardStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  ExecutionContext local_ctx;
  apply(node, values, dict, local_ctx);
}

void GuardStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict, ExecutionContext &ctx) {
  switch (mode_) {
  case Mode::SkipIfExists: {
    ctx.inc(&ExtractionMetrics::selector_attempts);
    const bool found =
        node.valid() &&
        detail::find_first_match(node.getRaw(), *selector_) != nullptr;
    if (!found) {
      ctx.inc(&ExtractionMetrics::selector_misses);
    } else {
      ctx.skip_item = true;
    }
    break;
  }
  case Mode::SkipIfEmpty:
    if (std::none_of(values.begin(), values.end(), has_non_whitespace)) {
      ctx.skip_item = true;
    }
    break;
  case Mode::AbortIfExists: {
    ctx.inc(&ExtractionMetrics::selector_attempts);
    const bool found =
        node.valid() &&
        detail::find_first_match(node.getRaw(), *selector_) != nullptr;
    if (!found) {
      ctx.inc(&ExtractionMetrics::selector_misses);
    } else {
      if (!key_.empty()) {
        jsoncons::json val = reason_.empty() ? jsoncons::json(true)
                                             : jsoncons::json(reason_);
        insert_into_json(dict, key_, std::move(val),
                         InsertOptions{InsertMode::Overwrite, false, true});
      }
      ctx.abort_scraper = true;
    }
    break;
  }
  }
}

namespace {

void apply_nav_node(Node target, std::string_view attr, bool own_text,
                    bool html, const std::shared_ptr<Extractor> &sub_extractor,
                    std::vector<std::string> &values, jsoncons::json &dict,
                    ExecutionContext &ctx) {
  if (!target.valid()) {
    return;
  }
  if (sub_extractor) {
    QueryResult sub_sel(target);
    ExtractionOptions opts;
    opts.inherit_from(ctx);
    opts.aborted = &ctx.abort_scraper;
    sub_extractor->extract(sub_sel, dict, "each", std::cerr, opts);
    return;
  }
  if (!attr.empty()) {
    if (auto a = target.Attribute(attr)) {
      values.push_back(*a);
    }
    return;
  }
  if (html) {
    values.push_back(lxq::dom::outerHtml(target.getRaw()));
    return;
  }
  if (own_text) {
    if (auto t = target.OwnText()) {
      values.push_back(trim_ws(*t));
    }
    return;
  }
  if (auto t = target.Text()) {
    values.push_back(trim_ws(*t));
  }
}

} // namespace

ClosestStep::ClosestStep(std::string_view selector, std::string_view attr,
                         bool own_text, bool html, bool include_self,
                         std::shared_ptr<Extractor> sub_extractor)
    : selector_(SelectorParser::Create(std::string(selector))), attr_(attr),
      own_text_(own_text), html_(html), include_self_(include_self),
      sub_extractor_(std::move(sub_extractor)) {}

void ClosestStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void ClosestStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  lxq::NativeNodePtr cur =
      include_self_ ? node.getRaw() : lxq::dom::parent(node.getRaw());
  while (cur != nullptr) {
    if (xml_helpers::is_element(cur) && selector_->matches(cur)) {
      apply_nav_node(Node(cur), attr_, own_text_, html_, sub_extractor_, values,
                     dict, ctx);
      return;
    }
    cur = lxq::dom::parent(cur);
  }
}

void ParentStep::apply(Node node, std::vector<std::string> &values,
                       jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void ParentStep::apply(Node node, std::vector<std::string> &values,
                       jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  lxq::NativeNodePtr p = lxq::dom::parent(node.getRaw());
  if (p != nullptr && xml_helpers::is_element(p)) {
    apply_nav_node(Node(p), attr_, own_text_, html_, sub_extractor_, values,
                   dict, ctx);
  }
}

SiblingsStep::SiblingsStep(std::string_view selector,
                           std::string_view direction, std::string_view attr,
                           bool own_text, bool html,
                           std::shared_ptr<Extractor> sub_extractor)
    : attr_(attr), own_text_(own_text), html_(html),
      sub_extractor_(std::move(sub_extractor)) {
  if (!selector.empty()) {
    selector_ = SelectorParser::Create(std::string(selector));
  }
  if (direction == "all" || direction.empty()) {
    direction_ = Direction::All;
  } else if (direction == "next") {
    direction_ = Direction::Next;
  } else if (direction == "prev") {
    direction_ = Direction::Prev;
  } else {
    throw std::invalid_argument(
        "siblings: direction must be 'all', 'next', or 'prev'");
  }
}

void SiblingsStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void SiblingsStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  lxq::NativeNodePtr self_raw = node.getRaw();
  lxq::NativeNodePtr p = lxq::dom::parent(self_raw);
  if (p == nullptr) {
    return;
  }

  bool seen_self = false;
  for (lxq::NativeNodePtr cur = lxq::dom::firstChild(p); cur != nullptr;
       cur = lxq::dom::nextSibling(cur)) {
    if (cur == self_raw) {
      seen_self = true;
      continue;
    }
    if (!xml_helpers::is_element(cur)) {
      continue;
    }
    if (direction_ == Direction::Prev && seen_self) {
      break;
    }
    if (direction_ == Direction::Next && !seen_self) {
      continue;
    }
    if (selector_ && !selector_->matches(cur)) {
      continue;
    }
    apply_nav_node(Node(cur), attr_, own_text_, html_, sub_extractor_, values,
                   dict, ctx);
  }
}

} // namespace scraper
