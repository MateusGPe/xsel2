#pragma once

#include "DomBackend.h"
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/val.h>
#endif

namespace lxq {

struct BrowserDocHandle {
  uint32_t doc_id = 0;
  NativeNodePtr doc_node = nullptr;
  NativeNodePtr root_node = nullptr;
  bool is_html = true;
  std::deque<BrowserNodeHandle> nodes;
  std::unordered_map<uint32_t, NativeNodePtr> id_map;

  [[nodiscard]] NativeNodePtr intern(uint32_t node_id, NodeType type);
};

namespace bridge {

[[nodiscard]] BrowserDocHandle *find_doc(uint32_t doc_id) noexcept;

#ifdef __EMSCRIPTEN__
[[nodiscard]] BrowserDocHandle *attach_dom(emscripten::val dom_node);
[[nodiscard]] emscripten::val get_node_val(NativeNodePtr node);
[[nodiscard]] emscripten::val get_doc_val(NativeDocPtr doc);
[[nodiscard]] NativeNodePtr intern_js_node(BrowserDocHandle *doc,
                                           emscripten::val js_node);
#endif

[[nodiscard]] std::vector<NativeNodePtr>
query_selector_all(NativeNodePtr root, std::string_view css);
[[nodiscard]] NativeNodePtr query_selector_first(NativeNodePtr root,
                                                 std::string_view css);
[[nodiscard]] bool matches_selector(NativeNodePtr node, std::string_view css);
[[nodiscard]] NativeNodePtr closest_selector(NativeNodePtr node,
                                             std::string_view css);
[[nodiscard]] bool validate_selector(std::string_view css);

[[nodiscard]] std::vector<std::pair<std::string, std::string>>
get_all_attributes(NativeNodePtr node);

} // namespace bridge
} // namespace lxq
