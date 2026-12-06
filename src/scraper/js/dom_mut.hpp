#pragma once

#include <lxml2-query.h>
#include <string_view>

namespace scraper::js::dom_mut {

/// Sets an attribute on an element node. Returns false if node is not an element.
bool set_attribute(lxq::NativeNodePtr node, std::string_view name,
                   std::string_view value);

/// Removes an attribute from an element node. Returns false if node is not an element.
bool remove_attribute(lxq::NativeNodePtr node, std::string_view name);

/// Replaces all children of `node` with a single text node containing `text`.
bool set_text_content(lxq::NativeDocPtr doc, lxq::NativeNodePtr node,
                      std::string_view text);

/// Parses `html` as an HTML fragment and replaces the children of `node`.
bool set_inner_html(lxq::NativeDocPtr doc, lxq::NativeNodePtr node,
                    std::string_view html);

/// Creates a new element node owned by `doc`.
[[nodiscard]] lxq::NativeNodePtr create_element(lxq::NativeDocPtr doc,
                                                std::string_view tag);

/// Creates a new text node owned by `doc`.
[[nodiscard]] lxq::NativeNodePtr create_text_node(lxq::NativeDocPtr doc,
                                                  std::string_view text);

/// Unlinks `child` (if attached) and appends it as the last child of `parent`.
bool append_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child);

/// Removes and frees `child` if its parent is `parent`.
bool remove_child(lxq::NativeNodePtr parent, lxq::NativeNodePtr child);

/// Unlinks and frees `node` from its parent.
bool remove_node(lxq::NativeNodePtr node);

} // namespace scraper::js::dom_mut
