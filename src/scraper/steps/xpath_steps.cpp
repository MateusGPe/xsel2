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
#ifdef XSEL_USE_BROWSER_DOM
#include "browser_dom_bridge.hpp"
#include <emscripten/val.h>
#endif
#include <memory>
#include <sstream>
#include <stdexcept>

namespace scraper {

using xml_helpers::is_element;
using xsel::common::trim_ws;

namespace {

#ifdef LXQ_BACKEND_LIBXML2
#if LIBXML_VERSION >= 21200
void silent_xpath_error(void *, const xmlError *) noexcept {}
#elif defined(XSEL_USE_BROWSER_DOM)
  if (!node.valid()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }
  lxq::NativeDocPtr doc = lxq::dom::ownerDoc(node.getRaw());
  emscripten::val js_doc = lxq::bridge::get_doc_val(doc);
  emscripten::val js_node = lxq::bridge::get_node_val(node.getRaw());
  if (js_doc.isNull() || js_doc.isUndefined() || js_node.isNull() ||
      js_node.isUndefined()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }

  emscripten::val res = emscripten::val::null();
  try {
    res = js_doc.call<emscripten::val>(
        "evaluate", expr_, js_node, emscripten::val::null(),
        0 /* XPathResult.ANY_TYPE */, emscripten::val::null());
  } catch (...) {
    ctx.inc(&ExtractionMetrics::xpath_errors);
    throw std::runtime_error("xpath: invalid expression '" + expr_ + "'");
  }

  const int rtype = res["resultType"].as<int>();
  const size_t before_size = values.size();
  // XPathResult: 1=NUMBER_TYPE, 2=STRING_TYPE, 3=BOOLEAN_TYPE,
  // 4=UNORDERED_NODE_ITERATOR_TYPE, 5=ORDERED_NODE_ITERATOR_TYPE
  if (rtype == 1) {
    values.push_back(xsel::common::format_double_short(res["numberValue"].as<double>()));
  } else if (rtype == 2) {
    values.push_back(res["stringValue"].as<std::string>());
  } else if (rtype == 3) {
    values.emplace_back(res["booleanValue"].as<bool>() ? "true" : "false");
  } else if (rtype == 4 || rtype == 5 || rtype == 6 || rtype == 7) {
    if (rtype == 6 || rtype == 7) {
      const unsigned len = res["snapshotLength"].as<unsigned>();
      for (unsigned i = 0; i < len; ++i) {
        emscripten::val item = res.call<emscripten::val>("snapshotItem", i);
        lxq::NativeNodePtr n = lxq::bridge::intern_js_node(doc, item);
        if (n == nullptr) {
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
    } else {
      while (true) {
        emscripten::val item = res.call<emscripten::val>("iterateNext");
        if (item.isNull() || item.isUndefined()) {
          break;
        }
        lxq::NativeNodePtr n = lxq::bridge::intern_js_node(doc, item);
        if (n == nullptr) {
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
  }
  if (values.size() == before_size) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
  }
#else
void silent_xpath_error(void *, xmlErrorPtr) noexcept {}
#endif
#endif



/// values; throws XPathTypeException on map or function items.
#ifdef XSEL_USE_XPATH3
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
    values.push_back(xsel::common::format_double_short(obj->floatval));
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
#elif defined(XSEL_USE_BROWSER_DOM)
  if (!node.valid()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }
  lxq::NativeDocPtr doc = lxq::dom::ownerDoc(node.getRaw());
  emscripten::val js_doc = lxq::bridge::get_doc_val(doc);
  emscripten::val js_node = lxq::bridge::get_node_val(node.getRaw());
  if (js_doc.isNull() || js_doc.isUndefined() || js_node.isNull() ||
      js_node.isUndefined()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }

  emscripten::val res = emscripten::val::null();
  try {
    res = js_doc.call<emscripten::val>(
        "evaluate", expr_, js_node, emscripten::val::null(),
        0 /* XPathResult.ANY_TYPE */, emscripten::val::null());
  } catch (...) {
    ctx.inc(&ExtractionMetrics::xpath_errors);
    throw std::runtime_error("xpath: invalid expression '" + expr_ + "'");
  }

  const int rtype = res["resultType"].as<int>();
  const size_t before_size = values.size();
  // XPathResult: 1=NUMBER_TYPE, 2=STRING_TYPE, 3=BOOLEAN_TYPE,
  // 4=UNORDERED_NODE_ITERATOR_TYPE, 5=ORDERED_NODE_ITERATOR_TYPE
  if (rtype == 1) {
    values.push_back(xsel::common::format_double_short(res["numberValue"].as<double>()));
  } else if (rtype == 2) {
    values.push_back(res["stringValue"].as<std::string>());
  } else if (rtype == 3) {
    values.emplace_back(res["booleanValue"].as<bool>() ? "true" : "false");
  } else if (rtype == 4 || rtype == 5 || rtype == 6 || rtype == 7) {
    if (rtype == 6 || rtype == 7) {
      const unsigned len = res["snapshotLength"].as<unsigned>();
      for (unsigned i = 0; i < len; ++i) {
        emscripten::val item = res.call<emscripten::val>("snapshotItem", i);
        lxq::NativeNodePtr n = lxq::bridge::intern_js_node(doc, item);
        if (n == nullptr) {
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
    } else {
      while (true) {
        emscripten::val item = res.call<emscripten::val>("iterateNext");
        if (item.isNull() || item.isUndefined()) {
          break;
        }
        lxq::NativeNodePtr n = lxq::bridge::intern_js_node(doc, item);
        if (n == nullptr) {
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
#elif defined(XSEL_USE_BROWSER_DOM)
  if (!node.valid()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }
  lxq::NativeDocPtr doc = lxq::dom::ownerDoc(node.getRaw());
  emscripten::val js_doc = lxq::bridge::get_doc_val(doc);
  emscripten::val js_node = lxq::bridge::get_node_val(node.getRaw());
  if (js_doc.isNull() || js_doc.isUndefined() || js_node.isNull() ||
      js_node.isUndefined()) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
    return;
  }

  emscripten::val res = emscripten::val::null();
  try {
    res = js_doc.call<emscripten::val>(
        "evaluate", expr_, js_node, emscripten::val::null(),
        0 /* XPathResult.ANY_TYPE */, emscripten::val::null());
  } catch (...) {
    ctx.inc(&ExtractionMetrics::xpath_errors);
    throw std::runtime_error("xpath: invalid expression '" + expr_ + "'");
  }

  const int rtype = res["resultType"].as<int>();
  const size_t before_size = values.size();
  // XPathResult: 1=NUMBER_TYPE, 2=STRING_TYPE, 3=BOOLEAN_TYPE,
  // 4=UNORDERED_NODE_ITERATOR_TYPE, 5=ORDERED_NODE_ITERATOR_TYPE
  if (rtype == 1) {
    values.push_back(xsel::common::format_double_short(res["numberValue"].as<double>()));
  } else if (rtype == 2) {
    values.push_back(res["stringValue"].as<std::string>());
  } else if (rtype == 3) {
    values.emplace_back(res["booleanValue"].as<bool>() ? "true" : "false");
  } else if (rtype == 4 || rtype == 5 || rtype == 6 || rtype == 7) {
    if (rtype == 6 || rtype == 7) {
      const unsigned len = res["snapshotLength"].as<unsigned>();
      for (unsigned i = 0; i < len; ++i) {
        emscripten::val item = res.call<emscripten::val>("snapshotItem", i);
        lxq::NativeNodePtr n = lxq::bridge::intern_js_node(doc, item);
        if (n == nullptr) {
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
    } else {
      while (true) {
        emscripten::val item = res.call<emscripten::val>("iterateNext");
        if (item.isNull() || item.isUndefined()) {
          break;
        }
        lxq::NativeNodePtr n = lxq::bridge::intern_js_node(doc, item);
        if (n == nullptr) {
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
  }
  if (values.size() == before_size) {
    ctx.inc(&ExtractionMetrics::xpath_misses);
  }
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


} // namespace scraper
