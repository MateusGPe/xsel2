#include "Node.h"
#include "QueryResult.h"
#include "Selector.h"
#include "browser_dom_bridge.hpp"
#include <unordered_set>

// ── Selector & SelectorParser ────────────────────────────────────────────────

bool Selector::matches(lxq::NativeNodePtr node) const {
  return lxq::bridge::matches_selector(node, css_);
}

Selector::NodeSet Selector::Filter(NodeSet nodes) const {
  NodeSet out;
  for (lxq::NativeNodePtr n : nodes) {
    if (matches(n)) {
      out.insert(n);
    }
  }
  return out;
}

Selector::NodeSet Selector::MatchAll(lxq::NativeNodePtr node) const {
  NodeList list = MatchAllOrdered(node);
  return NodeSet(list.begin(), list.end());
}

Selector::NodeList Selector::MatchAllOrdered(lxq::NativeNodePtr node) const {
  return lxq::bridge::query_selector_all(node, css_);
}

SelectorPtr SelectorParser::Create(std::string_view css) {
  if (!lxq::bridge::validate_selector(css)) {
    return nullptr;
  }
  return std::make_shared<Selector>(std::string(css));
}

// ── QueryResult ──────────────────────────────────────────────────────────────

QueryResult QueryResult::Find(std::string_view selector) const {
  SelectorPtr sel = SelectorParser::Create(selector);
  return sel ? Find(sel) : QueryResult{};
}

QueryResult QueryResult::Find(const SelectorPtr &selector) const {
  if (!selector || nodes_.empty()) {
    return {};
  }
  NodeList out;
  std::unordered_set<lxq::NativeNodePtr> seen;
  for (lxq::NativeNodePtr n : nodes_) {
    for (lxq::NativeNodePtr m : selector->MatchAllOrdered(n)) {
      if (seen.insert(m).second) {
        out.push_back(m);
      }
    }
  }
  return QueryResult(std::move(out));
}

// ── Node ─────────────────────────────────────────────────────────────────────

std::optional<Node> Node::Parent() const {
  lxq::NativeNodePtr p = lxq::dom::parent(node_);
  return p != nullptr ? std::optional<Node>(Node(p)) : std::nullopt;
}

std::optional<Node> Node::ParentElement() const {
  for (lxq::NativeNodePtr p = lxq::dom::parent(node_); p != nullptr;
       p = lxq::dom::parent(p)) {
    if (lxq::dom::nodeType(p) == lxq::NodeType::Element) {
      return Node(p);
    }
  }
  return std::nullopt;
}

std::optional<Node> Node::Root() const {
  lxq::NativeDocPtr d = lxq::dom::ownerDoc(node_);
  lxq::NativeNodePtr r = lxq::dom::docRoot(d);
  return r != nullptr ? std::optional<Node>(Node(r)) : std::nullopt;
}

std::optional<Node> Node::NextSibling() const {
  lxq::NativeNodePtr s = lxq::dom::nextSibling(node_);
  return s != nullptr ? std::optional<Node>(Node(s)) : std::nullopt;
}

std::optional<Node> Node::PrevSibling() const {
  lxq::NativeNodePtr s = lxq::dom::prevSibling(node_);
  return s != nullptr ? std::optional<Node>(Node(s)) : std::nullopt;
}

std::optional<Node> Node::ChildAt(std::size_t i) const {
  std::size_t idx = 0;
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(node_); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (lxq::dom::nodeType(c) == lxq::NodeType::Element) {
      if (idx == i) {
        return Node(c);
      }
      ++idx;
    }
  }
  return std::nullopt;
}

unsigned long Node::ChildNum() const {
  unsigned long count = 0;
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(node_); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (lxq::dom::nodeType(c) == lxq::NodeType::Element) {
      ++count;
    }
  }
  return count;
}

std::optional<std::size_t> Node::ElementIndex() const noexcept {
  if (!IsElement()) {
    return std::nullopt;
  }
  std::size_t idx = 0;
  for (lxq::NativeNodePtr s = lxq::dom::prevSibling(node_); s != nullptr;
       s = lxq::dom::prevSibling(s)) {
    if (lxq::dom::nodeType(s) == lxq::NodeType::Element) {
      ++idx;
    }
  }
  return idx;
}

std::size_t Node::Depth() const noexcept {
  std::size_t d = 0;
  for (lxq::NativeNodePtr p = lxq::dom::parent(node_); p != nullptr;
       p = lxq::dom::parent(p)) {
    ++d;
  }
  return d;
}

std::optional<std::string> Node::Attribute(std::string_view key) const {
  return lxq::dom::getAttribute(node_, key);
}

std::optional<std::string> Node::Id() const { return Attribute("id"); }

std::optional<std::string> Node::Text() const {
  if (!valid()) {
    return std::nullopt;
  }
  return lxq::dom::nodeContent(node_);
}

std::optional<std::string> Node::OwnText() const {
  if (!valid()) {
    return std::nullopt;
  }
  if (IsText()) {
    return std::string(TextData());
  }
  std::string out;
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(node_); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    const auto t = lxq::dom::nodeType(c);
    if (t == lxq::NodeType::Text || t == lxq::NodeType::CData) {
      out.append(lxq::dom::textData(c));
    }
  }
  return out;
}

std::optional<std::string> Node::TextNormalized() const {
  auto t = Text();
  return t ? std::optional<std::string>(normalizeHtmlText(*t)) : std::nullopt;
}

std::optional<std::string> Node::OwnTextNormalized() const {
  auto t = OwnText();
  return t ? std::optional<std::string>(normalizeHtmlText(*t)) : std::nullopt;
}

std::optional<std::string> Node::Content() const { return Text(); }

std::optional<std::string> Node::TagName() const {
  if (!IsElement()) {
    return std::nullopt;
  }
  return lxq::dom::tagName(node_);
}

std::optional<std::string> Node::LocalName() const {
  if (!IsElement()) {
    return std::nullopt;
  }
  return std::string(lxq::dom::localName(node_));
}

std::optional<std::string> Node::Prefix() const {
  std::string p = lxq::dom::prefix(node_);
  return p.empty() ? std::nullopt : std::optional<std::string>(std::move(p));
}

std::optional<std::string> Node::NamespaceUri() const {
  std::string ns = lxq::dom::namespaceUri(node_);
  return ns.empty() ? std::nullopt : std::optional<std::string>(std::move(ns));
}

std::optional<std::string> Node::OuterHtml() const {
  if (!valid()) {
    return std::nullopt;
  }
  return lxq::dom::outerHtml(node_);
}

std::optional<std::string> Node::InnerHtml() const {
  if (!valid()) {
    return std::nullopt;
  }
  return lxq::dom::innerHtml(node_);
}

Node::AttributeList Node::Attributes() const {
  AttributeList out;
  for (auto &[k, v] : lxq::bridge::get_all_attributes(node_)) {
    out.emplace(std::move(k), std::move(v));
  }
  return out;
}

QueryResult Node::NextSiblings() const {
  QueryResult::NodeList out;
  for (lxq::NativeNodePtr s = lxq::dom::nextSibling(node_); s != nullptr;
       s = lxq::dom::nextSibling(s)) {
    if (lxq::dom::nodeType(s) == lxq::NodeType::Element) {
      out.push_back(s);
    }
  }
  return QueryResult(std::move(out));
}

QueryResult Node::PrevSiblings() const {
  QueryResult::NodeList out;
  for (lxq::NativeNodePtr s = lxq::dom::prevSibling(node_); s != nullptr;
       s = lxq::dom::prevSibling(s)) {
    if (lxq::dom::nodeType(s) == lxq::NodeType::Element) {
      out.push_back(s);
    }
  }
  return QueryResult(std::move(out));
}

QueryResult Node::Siblings() const {
  QueryResult::NodeList out;
  lxq::NativeNodePtr p = lxq::dom::parent(node_);
  if (p == nullptr) {
    return {};
  }
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(p); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (c != node_ && lxq::dom::nodeType(c) == lxq::NodeType::Element) {
      out.push_back(c);
    }
  }
  return QueryResult(std::move(out));
}

QueryResult Node::Find(std::string_view selector) const {
  return QueryResult(lxq::bridge::query_selector_all(node_, selector));
}

QueryResult Node::Find(const SelectorPtr &selector) const {
  if (!selector || !valid()) {
    return {};
  }
  return QueryResult(selector->MatchAllOrdered(node_));
}

std::optional<Node> Node::FindFirst(std::string_view selector) const {
  lxq::NativeNodePtr hit = lxq::bridge::query_selector_first(node_, selector);
  return hit != nullptr ? std::optional<Node>(Node(hit)) : std::nullopt;
}

std::optional<Node> Node::FindFirst(const SelectorPtr &selector) const {
  if (!selector || !valid()) {
    return std::nullopt;
  }
  return FindFirst(selector->toString());
}

bool Node::Matches(std::string_view selector) const {
  return lxq::bridge::matches_selector(node_, selector);
}

bool Node::Matches(const SelectorPtr &selector) const {
  return selector != nullptr && selector->matches(node_);
}

QueryResult Node::Children() const {
  QueryResult::NodeList out;
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(node_); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (lxq::dom::nodeType(c) == lxq::NodeType::Element) {
      out.push_back(c);
    }
  }
  return QueryResult(std::move(out));
}

QueryResult Node::ChildNodes() const {
  QueryResult::NodeList out;
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(node_); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    out.push_back(c);
  }
  return QueryResult(std::move(out));
}

QueryResult Node::Ancestors() const {
  QueryResult::NodeList out;
  for (lxq::NativeNodePtr p = lxq::dom::parent(node_); p != nullptr;
       p = lxq::dom::parent(p)) {
    if (lxq::dom::nodeType(p) == lxq::NodeType::Element) {
      out.push_back(p);
    }
  }
  return QueryResult(std::move(out));
}

QueryResult Node::Descendants() const {
  QueryResult::NodeList out;
  std::vector<lxq::NativeNodePtr> stack;
  for (lxq::NativeNodePtr c = lxq::dom::lastChild(node_); c != nullptr;
       c = lxq::dom::prevSibling(c)) {
    stack.push_back(c);
  }
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    out.push_back(cur);
    for (lxq::NativeNodePtr c = lxq::dom::lastChild(cur); c != nullptr;
         c = lxq::dom::prevSibling(c)) {
      stack.push_back(c);
    }
  }
  return QueryResult(std::move(out));
}

bool Node::HasAttribute(std::string_view key) const {
  return lxq::dom::hasAttribute(node_, key);
}

std::vector<std::string> Node::Classes() const {
  std::vector<std::string> out;
  auto cls = Attribute("class");
  if (!cls || cls->empty()) {
    return out;
  }
  std::size_t i = 0;
  while (i < cls->size()) {
    while (i < cls->size() && isAsciiSpace((*cls)[i])) {
      ++i;
    }
    const std::size_t start = i;
    while (i < cls->size() && !isAsciiSpace((*cls)[i])) {
      ++i;
    }
    if (i > start) {
      out.emplace_back(cls->substr(start, i - start));
    }
  }
  return out;
}

bool Node::HasClass(std::string_view className) const {
  if (className.empty()) {
    return false;
  }
  for (const auto &c : Classes()) {
    if (c == className) {
      return true;
    }
  }
  return false;
}

std::optional<Node> Node::Closest(std::string_view selector) const {
  lxq::NativeNodePtr hit = lxq::bridge::closest_selector(node_, selector);
  return hit != nullptr ? std::optional<Node>(Node(hit)) : std::nullopt;
}

std::optional<Node> Node::Closest(const SelectorPtr &selector) const {
  if (!selector) {
    return std::nullopt;
  }
  return Closest(selector->toString());
}

std::optional<Node> Node::FirstElementChild() const {
  for (lxq::NativeNodePtr c = lxq::dom::firstChild(node_); c != nullptr;
       c = lxq::dom::nextSibling(c)) {
    if (lxq::dom::nodeType(c) == lxq::NodeType::Element) {
      return Node(c);
    }
  }
  return std::nullopt;
}

std::optional<Node> Node::LastElementChild() const {
  for (lxq::NativeNodePtr c = lxq::dom::lastChild(node_); c != nullptr;
       c = lxq::dom::prevSibling(c)) {
    if (lxq::dom::nodeType(c) == lxq::NodeType::Element) {
      return Node(c);
    }
  }
  return std::nullopt;
}

std::optional<Node> Node::FirstChild() const {
  lxq::NativeNodePtr c = lxq::dom::firstChild(node_);
  return c != nullptr ? std::optional<Node>(Node(c)) : std::nullopt;
}

std::optional<Node> Node::LastChild() const {
  lxq::NativeNodePtr c = lxq::dom::lastChild(node_);
  return c != nullptr ? std::optional<Node>(Node(c)) : std::nullopt;
}

std::optional<Node> Node::NextNode() const {
  if (!valid()) {
    return std::nullopt;
  }
  if (lxq::NativeNodePtr fc = lxq::dom::firstChild(node_)) {
    return Node(fc);
  }
  for (lxq::NativeNodePtr cur = node_; cur != nullptr;
       cur = lxq::dom::parent(cur)) {
    if (lxq::NativeNodePtr ns = lxq::dom::nextSibling(cur)) {
      return Node(ns);
    }
  }
  return std::nullopt;
}

std::optional<Node> Node::PrevNode() const {
  if (!valid()) {
    return std::nullopt;
  }
  if (lxq::NativeNodePtr ps = lxq::dom::prevSibling(node_)) {
    while (lxq::NativeNodePtr lc = lxq::dom::lastChild(ps)) {
      ps = lc;
    }
    return Node(ps);
  }
  lxq::NativeNodePtr p = lxq::dom::parent(node_);
  return p != nullptr ? std::optional<Node>(Node(p)) : std::nullopt;
}
