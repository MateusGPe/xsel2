#include "Document.h"
#include "browser_dom_bridge.hpp"

#ifdef __EMSCRIPTEN__
Document Document::fromBrowserDom(emscripten::val dom_node) {
  Document doc;
  lxq::BrowserDocHandle *handle = lxq::bridge::attach_dom(dom_node);
  doc.htmldoc_.reset(handle);
  doc.root_ = handle->root_node;
  return doc;
}
#endif

bool Document::parse(std::string_view) { return false; }
bool Document::parseMemory(std::string_view) { return false; }
bool Document::parseXml(std::string_view) { return false; }
bool Document::parseXmlMemory(std::string_view) { return false; }

QueryResult Document::Find(std::string_view selector) const {
  if (!isValid()) {
    return {};
  }
  return Node(root_).Find(selector);
}

QueryResult Document::Find(const SelectorPtr &selector) const {
  if (!isValid() || !selector) {
    return {};
  }
  return Node(root_).Find(selector);
}

std::optional<Node> Document::FindFirst(std::string_view selector) const {
  if (!isValid()) {
    return std::nullopt;
  }
  return Node(root_).FindFirst(selector);
}

std::optional<Node> Document::FindFirst(const SelectorPtr &selector) const {
  if (!isValid() || !selector) {
    return std::nullopt;
  }
  return Node(root_).FindFirst(selector);
}
