#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lxq {

enum class NodeType {
  Element,
  Attribute,
  Text,
  CData,
  Comment,
  Document,
  HtmlDocument,
  DocumentType,
  ProcessingInstruction,
  Namespace,
  Unknown
};

struct BrowserDocHandle;

struct BrowserNodeHandle {
  uint32_t doc_id = 0;
  uint32_t node_id = 0;
  NodeType type = NodeType::Unknown;
  bool has_local_name = false;
  std::string local_name;
  bool has_text_data = false;
  std::string text_data;
};

using NativeNodePtr = BrowserNodeHandle *;
using NativeDocPtr = BrowserDocHandle *;

namespace dom {

inline void ensureInit() noexcept {}
void freeDoc(NativeDocPtr doc) noexcept;

[[nodiscard]] NativeNodePtr docAsNode(NativeDocPtr doc) noexcept;
[[nodiscard]] NativeNodePtr docRoot(NativeDocPtr doc) noexcept;
[[nodiscard]] NativeDocPtr ownerDoc(NativeNodePtr node) noexcept;
[[nodiscard]] bool isHtmlDoc(NativeDocPtr doc) noexcept;

[[nodiscard]] NodeType nodeType(NativeNodePtr node) noexcept;
[[nodiscard]] std::string_view localName(NativeNodePtr node) noexcept;
[[nodiscard]] std::string tagName(NativeNodePtr node);
[[nodiscard]] std::string prefix(NativeNodePtr node);
[[nodiscard]] std::string namespaceUri(NativeNodePtr node);

[[nodiscard]] std::optional<std::string> getAttribute(NativeNodePtr node,
                                                      std::string_view key);
[[nodiscard]] bool hasAttribute(NativeNodePtr node, std::string_view key);

[[nodiscard]] std::string_view textData(NativeNodePtr node) noexcept;
[[nodiscard]] std::string nodeContent(NativeNodePtr node);
[[nodiscard]] std::string outerHtml(NativeNodePtr node);
[[nodiscard]] std::string innerHtml(NativeNodePtr node);

[[nodiscard]] NativeNodePtr parent(NativeNodePtr node) noexcept;
[[nodiscard]] NativeNodePtr firstChild(NativeNodePtr node) noexcept;
[[nodiscard]] NativeNodePtr lastChild(NativeNodePtr node) noexcept;
[[nodiscard]] NativeNodePtr nextSibling(NativeNodePtr node) noexcept;
[[nodiscard]] NativeNodePtr prevSibling(NativeNodePtr node) noexcept;

} // namespace dom
} // namespace lxq
