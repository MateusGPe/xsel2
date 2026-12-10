#pragma once

#include "DomBackend.h"
#include "Node.h"
#include "Platform.h"
#include "QueryResult.h"
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>

#ifdef __EMSCRIPTEN__
#include <emscripten/val.h>
#endif

class LXQ_API Document {
public:
  Document() noexcept : htmldoc_(nullptr, &lxq::dom::freeDoc), root_(nullptr) {}

  Document(const Document &) = delete;
  Document &operator=(const Document &) = delete;

  Document(Document &&other) noexcept
      : htmldoc_(std::move(other.htmldoc_)), root_(other.root_) {
    other.root_ = nullptr;
  }

  Document &operator=(Document &&other) noexcept {
    if (this != &other) {
      htmldoc_ = std::move(other.htmldoc_);
      root_ = other.root_;
      other.root_ = nullptr;
    }
    return *this;
  }

  ~Document() = default;

#ifdef __EMSCRIPTEN__
  /// Attaches a live browser Document or Element without parsing HTML.
  [[nodiscard]] static Document fromBrowserDom(emscripten::val dom_node);
#endif

  /// HTML/XML string parsing is unsupported in Live Browser DOM mode.
  bool parse(std::string_view input);
  bool parseMemory(std::string_view input);
  bool parseXml(std::string_view input);
  bool parseXmlMemory(std::string_view input);

  [[nodiscard]] QueryResult Find(std::string_view selector) const;
  [[nodiscard]] QueryResult Find(const SelectorPtr &selector) const;
  [[nodiscard]] std::optional<Node> FindFirst(std::string_view selector) const;
  [[nodiscard]] std::optional<Node>
  FindFirst(const SelectorPtr &selector) const;

  [[nodiscard]] std::optional<Node> root() const noexcept {
    return root_ != nullptr ? std::optional<Node>(Node(root_)) : std::nullopt;
  }
  [[nodiscard]] std::optional<Node> documentNode() const noexcept {
    lxq::NativeNodePtr dn = lxq::dom::docAsNode(htmldoc_.get());
    return dn != nullptr ? std::optional<Node>(Node(dn)) : std::nullopt;
  }
  [[nodiscard]] bool isHtml() const noexcept {
    return lxq::dom::isHtmlDoc(htmldoc_.get());
  }

  [[nodiscard]] lxq::NativeNodePtr getNativeRoot() const noexcept {
    return root_;
  }
  [[nodiscard]] lxq::NativeDocPtr getNativeDoc() const noexcept {
    return htmldoc_.get();
  }

  [[nodiscard]] bool isValid() const noexcept {
    return htmldoc_ && root_ != nullptr;
  }

protected:
  std::unique_ptr<std::remove_pointer_t<lxq::NativeDocPtr>,
                  void (*)(lxq::NativeDocPtr) noexcept>
      htmldoc_;
  lxq::NativeNodePtr root_{nullptr};
};
