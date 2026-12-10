#include "scraper/js/dom_mut.hpp"
#if defined(XSEL_USE_BROWSER_DOM)
#include "browser_dom_bridge.hpp"
#endif
#include <cstring>
#include <limits>
#include <string>

namespace scraper::js::dom_mut {

#if defined(XSEL_USE_BROWSER_DOM)

namespace {

bool is_element_node(lxq::NativeNodePtr node) noexcept {
  return node != nullptr && lxq::dom::nodeType(node) == lxq::NodeType::Element;
}

} // namespace

bool set_attribute(lxq::NativeNodePtr node, std::string_view name,
                   std::string_view value) {
  if (!is_element_node(node) || name.empty()) {
    return false;
  }
  emscripten::val el = lxq::bridge::get_node_val(node);
  if (el.isNull() || el.isUndefined()) {
    return false;
  }
  el.call<void>("setAttribute", std::string(name), std::string(value));
  return true;
}

bool remove_attribute(lxq::NativeNodePtr node, std::string_view name) {
  if (!is_element_node(node) || name.empty()) {
    return false;
  }
  emscripten::val el = lxq::bridge::get_node_val(node);
  if (el.isNull() || el.isUndefined()) {
    return false;
  }
  el.call<void>("removeAttribute", std::string(name));
  return true;
}

bool set_text_content(lxq::NativeDocPtr, lxq::NativeNodePtr node,
                      std::string_view text) {
  if (node == nullptr) {
    return false;
  }
  emscripten::val n = lxq::bridge::get_node_val(node);
  if (n.isNull() || n.isUndefined()) {
    return false;
  }
  n.set("textContent", std::string(text));
  node->has_text_data = false;
  return true;
}

bool set_inner_html(lxq::NativeDocPtr, lxq::NativeNodePtr node,
                    std::string_view html) {
  if (!is_element_node(node)) {
    return false;
  }
  emscripten::val el = lxq::bridge::get_node_val(node);
  if (el.isNull() || el.isUndefined()) {
    return false;
  }
  el.set("innerHTML", std::string(html));
  return true;
}

lxq::NativeNodePtr create_element(lxq::NativeDocPtr doc, std::string_view tag) {
  if (doc == nullptr || tag.empty()) {
    return nullptr;
  }
  emscripten::val d = lxq::bridge::get_doc_val(doc);
  if (d.isNull() || d.isUndefined()) {
    return nullptr;
  }
  emscripten::val el = d.call<emscripten::val>("createElement", std::string(tag));
  return lxq::bridge::intern_js_node(doc, el);
}

lxq::NativeNodePtr create_text_node(lxq::NativeDocPtr doc,
                                    std::string_view text) {
  if (doc == nullptr) {
    return nullptr;
  }
  emscripten::val d = lxq::bridge::get_doc_val(doc);
  if (d.isNull() || d.isUndefined()) {
    return nullptr;
  }
  emscripten::val txt =
      d.call<emscripten::val>("createTextNode", std::string(text));
  return lxq::bridge::intern_js_node(doc, txt);
}

bool append_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child) {
  if (parent == nullptr || child == nullptr || parent == child) {
    return false;
  }
  emscripten::val p = lxq::bridge::get_node_val(parent);
  emscripten::val c = lxq::bridge::get_node_val(child);
  if (p.isNull() || p.isUndefined() || c.isNull() || c.isUndefined()) {
    return false;
  }
  p.call<emscripten::val>("appendChild", c);
  return true;
}

bool remove_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child) {
  if (parent == nullptr || child == nullptr) {
    return false;
  }
  emscripten::val p = lxq::bridge::get_node_val(parent);
  emscripten::val c = lxq::bridge::get_node_val(child);
  if (p.isNull() || p.isUndefined() || c.isNull() || c.isUndefined()) {
    return false;
  }
  p.call<emscripten::val>("removeChild", c);
  return true;
}

bool remove_node(lxq::NativeNodePtr node) {
  if (node == nullptr) {
    return false;
  }
  emscripten::val n = lxq::bridge::get_node_val(node);
  if (n.isNull() || n.isUndefined()) {
    return false;
  }
  emscripten::val p = n["parentNode"];
  if (p.isNull() || p.isUndefined()) {
    return false;
  }
  p.call<emscripten::val>("removeChild", n);
  return true;
}

#elif defined(LXQ_BACKEND_LEXBOR)

namespace {

const lxb_char_t *lxb_cstr(std::string_view sv) noexcept {
  return reinterpret_cast<const lxb_char_t *>(sv.empty() ? "" : sv.data());
}

bool is_element_node(lxq::NativeNodePtr node) noexcept {
  return node != nullptr && node->type == LXB_DOM_NODE_TYPE_ELEMENT;
}

void clear_children(lxq::NativeNodePtr node) noexcept {
  while (node->first_child != nullptr) {
    lxb_dom_node_destroy_deep(node->first_child);
  }
}

} // namespace

bool set_attribute(lxq::NativeNodePtr node, std::string_view name,
                   std::string_view value) {
  if (!is_element_node(node) || name.empty()) {
    return false;
  }
  auto *el = lxb_dom_interface_element(node);
  return lxb_dom_element_set_attribute(
             el, lxb_cstr(name), name.size(),
             lxb_cstr(value), value.size()) != nullptr;
}

bool remove_attribute(lxq::NativeNodePtr node, std::string_view name) {
  if (!is_element_node(node) || name.empty()) {
    return false;
  }
  auto *el = lxb_dom_interface_element(node);
  (void)lxb_dom_element_remove_attribute(
      el, reinterpret_cast<const lxb_char_t *>(name.data()), name.size());
  return true;
}

bool set_text_content(lxq::NativeDocPtr doc, lxq::NativeNodePtr node,
                      std::string_view text) {
  if (doc == nullptr || node == nullptr) {
    return false;
  }
  if (node->type == LXB_DOM_NODE_TYPE_TEXT ||
      node->type == LXB_DOM_NODE_TYPE_CDATA_SECTION) {
    return lxb_dom_character_data_replace(
               lxb_dom_interface_character_data(node),
               lxb_cstr(text), text.size(),
               0, lxb_dom_interface_character_data(node)->data.length) ==
           LXB_STATUS_OK;
  }
  if (!is_element_node(node)) {
    return false;
  }
  if (text.empty()) {
    clear_children(node);
    return true;
  }
  lxq::NativeNodePtr txt = create_text_node(doc, text);
  if (txt == nullptr) {
    return false;
  }
  clear_children(node);
  return append_child(node, txt);
}

bool set_inner_html(lxq::NativeDocPtr doc, lxq::NativeNodePtr node,
                    std::string_view html) {
  if (doc == nullptr || !is_element_node(node)) {
    return false;
  }
  auto *el = lxb_html_interface_element(node);
  return lxb_html_element_inner_html_set(
             el, lxb_cstr(html), html.size()) != nullptr;
}

lxq::NativeNodePtr create_element(lxq::NativeDocPtr doc, std::string_view tag) {
  if (doc == nullptr || tag.empty()) {
    return nullptr;
  }
  lxb_dom_element_t *el = lxb_dom_document_create_element(
      &doc->dom_document, reinterpret_cast<const lxb_char_t *>(tag.data()),
      tag.size(), nullptr);
  return el != nullptr ? lxb_dom_interface_node(el) : nullptr;
}

lxq::NativeNodePtr create_text_node(lxq::NativeDocPtr doc,
                                    std::string_view text) {
  if (doc == nullptr) {
    return nullptr;
  }
  lxb_dom_text_t *txt = lxb_dom_document_create_text_node(
      &doc->dom_document, lxb_cstr(text), text.size());
  return txt != nullptr ? lxb_dom_interface_node(txt) : nullptr;
}

bool append_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child) {
  if (parent == nullptr || child == nullptr || parent == child) {
    return false;
  }
  for (lxq::NativeNodePtr cur = parent; cur != nullptr; cur = cur->parent) {
    if (cur == child) {
      return false;
    }
  }
  lxb_dom_node_remove(child);
  lxb_dom_node_insert_child(parent, child);
  return true;
}

bool remove_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child) {
  if (parent == nullptr || child == nullptr || child->parent != parent) {
    return false;
  }
  lxb_dom_node_destroy_deep(child);
  return true;
}

bool remove_node(lxq::NativeNodePtr node) {
  if (node == nullptr || node->parent == nullptr) {
    return false;
  }
  lxb_dom_node_destroy_deep(node);
  return true;
}

#else // LXQ_BACKEND_LIBXML2

namespace {

bool is_element_node(lxq::NativeNodePtr node) noexcept {
  return node != nullptr && node->type == XML_ELEMENT_NODE;
}

void clear_children(lxq::NativeNodePtr node) noexcept {
  while (node->children != nullptr) {
    xmlNodePtr c = node->children;
    xmlUnlinkNode(c);
    xmlFreeNode(c);
  }
}

xmlNodePtr find_body_element(xmlNodePtr root) noexcept {
  for (xmlNodePtr cur = root; cur != nullptr; cur = cur->next) {
    if (cur->type == XML_ELEMENT_NODE && cur->name != nullptr &&
        xmlStrcasecmp(cur->name, BAD_CAST "body") == 0) {
      return cur;
    }
    if (xmlNodePtr nested = find_body_element(cur->children); nested != nullptr) {
      return nested;
    }
  }
  return nullptr;
}

} // namespace

bool set_attribute(lxq::NativeNodePtr node, std::string_view name,
                   std::string_view value) {
  if (!is_element_node(node) || name.empty()) {
    return false;
  }
  const std::string name_str(name);
  const std::string val_str(value);
  return xmlSetProp(node, BAD_CAST name_str.c_str(),
                    BAD_CAST val_str.c_str()) != nullptr;
}

bool remove_attribute(lxq::NativeNodePtr node, std::string_view name) {
  if (!is_element_node(node) || name.empty()) {
    return false;
  }
  const std::string name_str(name);
  (void)xmlUnsetProp(node, BAD_CAST name_str.c_str());
  return true;
}

bool set_text_content(lxq::NativeDocPtr doc, lxq::NativeNodePtr node,
                      std::string_view text) {
  if (doc == nullptr || node == nullptr) {
    return false;
  }
  if (node->type == XML_TEXT_NODE || node->type == XML_CDATA_SECTION_NODE) {
    if (text.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
      return false;
    }
    xmlNodeSetContentLen(node, BAD_CAST(text.empty() ? "" : text.data()),
                         static_cast<int>(text.size()));
    return true;
  }
  if (!is_element_node(node)) {
    return false;
  }
  clear_children(node);
  if (text.empty()) {
    return true;
  }
  xmlNodePtr txt = create_text_node(doc, text);
  if (txt == nullptr) {
    return false;
  }
  return append_child(node, txt);
}

bool set_inner_html(lxq::NativeDocPtr doc, lxq::NativeNodePtr node,
                    std::string_view html) {
  if (doc == nullptr || !is_element_node(node)) {
    return false;
  }
  clear_children(node);
  if (html.empty()) {
    return true;
  }
  std::string wrapped;
  wrapped.reserve(html.size() + 48);
  wrapped.append("<!DOCTYPE html><html><body>");
  wrapped.append(html);
  wrapped.append("</body></html>");

  if (wrapped.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return false;
  }

  xmlDocPtr tmp_doc = htmlReadMemory(
      wrapped.data(), static_cast<int>(wrapped.size()), nullptr, "UTF-8",
      HTML_PARSE_RECOVER | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING |
          HTML_PARSE_NONET);
  if (tmp_doc == nullptr) {
    return false;
  }

  xmlNodePtr body = find_body_element(xmlDocGetRootElement(tmp_doc));
  if (body != nullptr) {
    while (body->children != nullptr) {
      xmlNodePtr child = body->children;
      xmlUnlinkNode(child);
      xmlSetTreeDoc(child, doc);
      xmlAddChild(node, child);
    }
  }
  xmlFreeDoc(tmp_doc);
  return body != nullptr;
}

lxq::NativeNodePtr create_element(lxq::NativeDocPtr doc, std::string_view tag) {
  if (doc == nullptr || tag.empty()) {
    return nullptr;
  }
  const std::string tag_str(tag);
  return xmlNewDocNode(doc, nullptr, BAD_CAST tag_str.c_str(), nullptr);
}

lxq::NativeNodePtr create_text_node(lxq::NativeDocPtr doc,
                                    std::string_view text) {
  if (doc == nullptr) {
    return nullptr;
  }
  if (text.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return nullptr;
  }
  const char *raw = text.empty() ? "" : text.data();
  return xmlNewDocTextLen(doc, BAD_CAST raw, static_cast<int>(text.size()));
}

bool append_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child) {
  if (parent == nullptr || child == nullptr || parent == child) {
    return false;
  }
  for (lxq::NativeNodePtr cur = parent; cur != nullptr; cur = cur->parent) {
    if (cur == child) {
      return false;
    }
  }
  xmlUnlinkNode(child);
  return xmlAddChild(parent, child) != nullptr;
}

bool remove_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child) {
  if (parent == nullptr || child == nullptr || child->parent != parent) {
    return false;
  }
  xmlUnlinkNode(child);
  xmlFreeNode(child);
  return true;
}

bool remove_node(lxq::NativeNodePtr node) {
  if (node == nullptr || node->parent == nullptr) {
    return false;
  }
  xmlUnlinkNode(node);
  xmlFreeNode(node);
  return true;
}

#endif

} // namespace scraper::js::dom_mut
