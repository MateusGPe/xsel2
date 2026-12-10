#pragma once

#include "DomBackend.h"
#include "Helpers.h"
#include "Platform.h"
#include "Selector.h"
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

class QueryResult;

class LXQ_API Node {
public:
  using AttributeList = std::unordered_map<std::string, std::string>;

  Node() = delete;
  Node(lxq::NativeNodePtr node) noexcept : node_(node) {}
  virtual ~Node() = default;

  [[nodiscard]] std::optional<Node> Parent() const;
  [[nodiscard]] std::optional<Node> ParentElement() const;
  [[nodiscard]] std::optional<Node> Root() const;
  [[nodiscard]] std::optional<Node> DocumentNode() const noexcept {
    lxq::NativeNodePtr dn = lxq::dom::docAsNode(lxq::dom::ownerDoc(node_));
    return dn != nullptr ? std::optional<Node>(Node(dn)) : std::nullopt;
  }
  [[nodiscard]] std::optional<Node> NextSibling() const;
  [[nodiscard]] std::optional<Node> PrevSibling() const;
  [[nodiscard]] std::optional<Node> ChildAt(std::size_t i) const;
  [[nodiscard]] unsigned long ChildNum() const;
  [[nodiscard]] std::optional<std::size_t> ElementIndex() const noexcept;
  [[nodiscard]] std::size_t Depth() const noexcept;
  [[nodiscard]] std::optional<std::string> Attribute(std::string_view key) const;
  [[nodiscard]] std::optional<std::string> Id() const;
  [[nodiscard]] std::optional<std::string> Text() const;
  [[nodiscard]] std::optional<std::string> OwnText() const;
  [[nodiscard]] std::optional<std::string> TextNormalized() const;
  [[nodiscard]] std::optional<std::string> OwnTextNormalized() const;
  [[nodiscard]] std::optional<std::string> Content() const;
  [[nodiscard]] std::string_view TextData() const noexcept {
    return lxq::dom::textData(node_);
  }
  [[nodiscard]] std::optional<std::string> TagName() const;
  [[nodiscard]] std::optional<std::string> LocalName() const;
  [[nodiscard]] std::string_view LocalNameView() const noexcept {
    return IsElement() ? lxq::dom::localName(node_) : std::string_view{};
  }
  [[nodiscard]] std::optional<std::string> Prefix() const;
  [[nodiscard]] std::optional<std::string> NamespaceUri() const;
  [[nodiscard]] std::optional<std::string> OuterHtml() const;
  [[nodiscard]] std::optional<std::string> InnerHtml() const;
  [[nodiscard]] std::optional<std::string> OuterXml() const { return OuterHtml(); }
  [[nodiscard]] std::optional<std::string> InnerXml() const { return InnerHtml(); }
  [[nodiscard]] AttributeList Attributes() const;

  [[nodiscard]] QueryResult NextSiblings() const;
  [[nodiscard]] QueryResult Siblings() const;
  [[nodiscard]] QueryResult Find(std::string_view selector) const;
  [[nodiscard]] QueryResult Find(const SelectorPtr &selector) const;
  [[nodiscard]] std::optional<Node> FindFirst(std::string_view selector) const;
  [[nodiscard]] std::optional<Node> FindFirst(const SelectorPtr &selector) const;
  [[nodiscard]] bool Matches(std::string_view selector) const;
  [[nodiscard]] bool Matches(const SelectorPtr &selector) const;
  [[nodiscard]] QueryResult PrevSiblings() const;
  [[nodiscard]] QueryResult Children() const;
  [[nodiscard]] QueryResult ChildNodes() const;
  [[nodiscard]] QueryResult Ancestors() const;
  [[nodiscard]] QueryResult Descendants() const;

  [[nodiscard]] bool HasAttribute(std::string_view key) const;
  [[nodiscard]] bool HasClass(std::string_view className) const;
  [[nodiscard]] std::vector<std::string> Classes() const;
  [[nodiscard]] std::optional<Node> Closest(std::string_view selector) const;
  [[nodiscard]] std::optional<Node> Closest(const SelectorPtr &selector) const;

  [[nodiscard]] std::optional<Node> FirstElementChild() const;
  [[nodiscard]] std::optional<Node> LastElementChild() const;
  [[nodiscard]] std::optional<Node> FirstChild() const;
  [[nodiscard]] std::optional<Node> LastChild() const;
  [[nodiscard]] std::optional<Node> NextNode() const;
  [[nodiscard]] std::optional<Node> PrevNode() const;

  template <typename Fn> void ForEachChild(Fn &&fn) const {
    for (lxq::NativeNodePtr c = lxq::dom::firstChild(node_); c != nullptr;
         c = lxq::dom::nextSibling(c)) {
      Node childNode(c);
      if constexpr (std::is_convertible_v<decltype(fn(childNode)), bool>) {
        if (!static_cast<bool>(fn(childNode))) {
          break;
        }
      } else {
        fn(childNode);
      }
    }
  }

  template <typename Fn> void ForEachChildReverse(Fn &&fn) const {
    for (lxq::NativeNodePtr c = lxq::dom::lastChild(node_); c != nullptr;
         c = lxq::dom::prevSibling(c)) {
      Node childNode(c);
      if constexpr (std::is_convertible_v<decltype(fn(childNode)), bool>) {
        if (!static_cast<bool>(fn(childNode))) {
          break;
        }
      } else {
        fn(childNode);
      }
    }
  }

  [[nodiscard]] lxq::NodeType Type() const noexcept {
    return lxq::dom::nodeType(node_);
  }
  [[nodiscard]] bool IsElement() const noexcept {
    return Type() == lxq::NodeType::Element;
  }
  [[nodiscard]] bool IsText() const noexcept {
    const auto t = Type();
    return t == lxq::NodeType::Text || t == lxq::NodeType::CData;
  }
  [[nodiscard]] bool IsComment() const noexcept {
    return Type() == lxq::NodeType::Comment;
  }
  [[nodiscard]] bool IsDocument() const noexcept {
    const auto t = Type();
    return t == lxq::NodeType::Document || t == lxq::NodeType::HtmlDocument;
  }
  [[nodiscard]] bool valid() const noexcept { return node_ != nullptr; }
  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
  [[nodiscard]] lxq::NativeNodePtr getRaw() const noexcept { return node_; }
  [[nodiscard]] operator lxq::NativeNodePtr() const noexcept { return node_; }

  [[nodiscard]] bool operator==(const Node &other) const noexcept {
    return node_ == other.node_;
  }
  [[nodiscard]] bool operator!=(const Node &other) const noexcept {
    return node_ != other.node_;
  }

protected:
  lxq::NativeNodePtr node_{nullptr};
};
