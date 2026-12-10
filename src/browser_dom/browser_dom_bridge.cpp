#include "browser_dom_bridge.hpp"
#include "Exceptions.h"
#include <cstdlib>
#include <emscripten.h>

namespace lxq {

namespace {

std::unordered_map<uint32_t, BrowserDocHandle *> &doc_registry() {
  static std::unordered_map<uint32_t, BrowserDocHandle *> reg;
  return reg;
}

std::string take_js_string(char *ptr) {
  if (ptr == nullptr) {
    return {};
  }
  std::string out(ptr);
  std::free(ptr);
  return out;
}

constexpr NodeType map_dom_node_type(int js_type, bool is_html_doc) noexcept {
  switch (js_type) {
  case 1:
    return NodeType::Element;
  case 2:
    return NodeType::Attribute;
  case 3:
    return NodeType::Text;
  case 4:
    return NodeType::CData;
  case 7:
    return NodeType::ProcessingInstruction;
  case 8:
    return NodeType::Comment;
  case 9:
    return is_html_doc ? NodeType::HtmlDocument : NodeType::Document;
  case 10:
    return NodeType::DocumentType;
  default:
    return NodeType::Unknown;
  }
}

// clang-format off
EM_JS(void, js_ensure_dom_registry, (), {
  if (!globalThis.__xsel2Dom) {
    globalThis.__xsel2Dom = {
      nextDocId: 1,
      docs: new Map(),
      intern(docId, node) {
        if (!node) return 0;
        const entry = this.docs.get(docId);
        if (!entry) return 0;
        let id = entry.nodeToId.get(node);
        if (id !== undefined) return id;
        id = entry.nodes.length;
        entry.nodes.push(node);
        entry.nodeToId.set(node, id);
        return id;
      },
      get(docId, nodeId) {
        const entry = this.docs.get(docId);
        if (!entry || nodeId <= 0 || nodeId >= entry.nodes.length) return null;
        return entry.nodes[nodeId];
      }
    };
  }
});

EM_JS(void, js_free_doc, (uint32_t doc_id), {
  if (globalThis.__xsel2Dom) {
    globalThis.__xsel2Dom.docs.delete(doc_id);
  }
});

EM_JS(int, js_node_type, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  return n ? (n.nodeType | 0) : 0;
});

EM_JS(uint32_t, js_parent_node, (uint32_t doc_id, uint32_t node_id, int *out_type), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  const p = n ? n.parentNode : null;
  if (!p) { setValue(out_type, 0, 'i32'); return 0; }
  setValue(out_type, p.nodeType | 0, 'i32');
  return globalThis.__xsel2Dom.intern(doc_id, p);
});

EM_JS(uint32_t, js_first_child, (uint32_t doc_id, uint32_t node_id, int *out_type), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  const c = n ? n.firstChild : null;
  if (!c) { setValue(out_type, 0, 'i32'); return 0; }
  setValue(out_type, c.nodeType | 0, 'i32');
  return globalThis.__xsel2Dom.intern(doc_id, c);
});

EM_JS(uint32_t, js_last_child, (uint32_t doc_id, uint32_t node_id, int *out_type), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  const c = n ? n.lastChild : null;
  if (!c) { setValue(out_type, 0, 'i32'); return 0; }
  setValue(out_type, c.nodeType | 0, 'i32');
  return globalThis.__xsel2Dom.intern(doc_id, c);
});

EM_JS(uint32_t, js_next_sibling, (uint32_t doc_id, uint32_t node_id, int *out_type), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  const s = n ? n.nextSibling : null;
  if (!s) { setValue(out_type, 0, 'i32'); return 0; }
  setValue(out_type, s.nodeType | 0, 'i32');
  return globalThis.__xsel2Dom.intern(doc_id, s);
});

EM_JS(uint32_t, js_prev_sibling, (uint32_t doc_id, uint32_t node_id, int *out_type), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  const s = n ? n.previousSibling : null;
  if (!s) { setValue(out_type, 0, 'i32'); return 0; }
  setValue(out_type, s.nodeType | 0, 'i32');
  return globalThis.__xsel2Dom.intern(doc_id, s);
});

EM_JS(char *, js_local_name, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n) return 0;
  const name = n.localName || n.nodeName || '';
  return stringToNewUTF8(String(name).toLowerCase());
});

EM_JS(char *, js_tag_name, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n) return 0;
  const name = n.tagName || n.nodeName || '';
  return stringToNewUTF8(String(name).toLowerCase());
});

EM_JS(char *, js_prefix, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || !n.prefix) return 0;
  return stringToNewUTF8(String(n.prefix));
});

EM_JS(char *, js_namespace_uri, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || !n.namespaceURI) return 0;
  return stringToNewUTF8(String(n.namespaceURI));
});

EM_JS(int, js_has_attribute, (uint32_t doc_id, uint32_t node_id, const char *key_ptr, int key_len), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || n.nodeType !== 1 || typeof n.hasAttribute !== 'function') return 0;
  return n.hasAttribute(UTF8ToString(key_ptr, key_len)) ? 1 : 0;
});

EM_JS(char *, js_get_attribute, (uint32_t doc_id, uint32_t node_id, const char *key_ptr, int key_len, int *out_found), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || n.nodeType !== 1 || typeof n.getAttribute !== 'function') {
    setValue(out_found, 0, 'i32');
    return 0;
  }
  const key = UTF8ToString(key_ptr, key_len);
  if (!n.hasAttribute(key)) {
    setValue(out_found, 0, 'i32');
    return 0;
  }
  setValue(out_found, 1, 'i32');
  const v = n.getAttribute(key);
  return stringToNewUTF8(v === null ? '' : String(v));
});

EM_JS(char *, js_text_data, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n) return 0;
  if (n.nodeType === 3 || n.nodeType === 4 || n.nodeType === 8) {
    return stringToNewUTF8(n.nodeValue || '');
  }
  return 0;
});

EM_JS(char *, js_node_content, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n) return 0;
  return stringToNewUTF8(n.textContent || '');
});

EM_JS(char *, js_outer_html, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n) return 0;
  if (n.outerHTML !== undefined) return stringToNewUTF8(n.outerHTML);
  if (n.nodeType === 9 && n.documentElement) return stringToNewUTF8(n.documentElement.outerHTML || '');
  if (n.nodeType === 3 || n.nodeType === 4) return stringToNewUTF8(n.nodeValue || '');
  return 0;
});

EM_JS(char *, js_inner_html, (uint32_t doc_id, uint32_t node_id), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n) return 0;
  if (n.innerHTML !== undefined) return stringToNewUTF8(n.innerHTML);
  if (n.nodeType === 9 && n.documentElement) return stringToNewUTF8(n.documentElement.innerHTML || '');
  return 0;
});

EM_JS(int, js_validate_selector, (const char *css_ptr, int css_len), {
  try {
    const css = UTF8ToString(css_ptr, css_len);
    if (!css || !css.trim()) return 0;
    if (typeof document !== 'undefined' && document.createDocumentFragment) {
      document.createDocumentFragment().querySelector(css);
    }
    return 1;
  } catch (e) {
    return 0;
  }
});

EM_JS(int, js_matches_selector, (uint32_t doc_id, uint32_t node_id, const char *css_ptr, int css_len), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || n.nodeType !== 1 || typeof n.matches !== 'function') return 0;
  try {
    return n.matches(UTF8ToString(css_ptr, css_len)) ? 1 : 0;
  } catch (e) {
    return 0;
  }
});

EM_JS(uint32_t, js_closest_selector, (uint32_t doc_id, uint32_t node_id, const char *css_ptr, int css_len, int *out_type), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || typeof n.closest !== 'function') { setValue(out_type, 0, 'i32'); return 0; }
  try {
    const res = n.closest(UTF8ToString(css_ptr, css_len));
    if (!res) { setValue(out_type, 0, 'i32'); return 0; }
    setValue(out_type, res.nodeType | 0, 'i32');
    return globalThis.__xsel2Dom.intern(doc_id, res);
  } catch (e) {
    setValue(out_type, 0, 'i32');
    return 0;
  }
});

EM_JS(uint32_t, js_query_selector_first, (uint32_t doc_id, uint32_t node_id, const char *css_ptr, int css_len, int *out_type), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || typeof n.querySelector !== 'function') { setValue(out_type, 0, 'i32'); return 0; }
  try {
    const res = n.querySelector(UTF8ToString(css_ptr, css_len));
    if (!res) { setValue(out_type, 0, 'i32'); return 0; }
    setValue(out_type, res.nodeType | 0, 'i32');
    return globalThis.__xsel2Dom.intern(doc_id, res);
  } catch (e) {
    setValue(out_type, 0, 'i32');
    return 0;
  }
});

EM_JS(uint32_t *, js_query_selector_all, (uint32_t doc_id, uint32_t node_id, const char *css_ptr, int css_len, int *out_count), {
  const n = globalThis.__xsel2Dom.get(doc_id, node_id);
  if (!n || typeof n.querySelectorAll !== 'function') {
    setValue(out_count, 0, 'i32');
    return 0;
  }
  try {
    const list = n.querySelectorAll(UTF8ToString(css_ptr, css_len));
    const len = list.length | 0;
    setValue(out_count, len, 'i32');
    if (len === 0) return 0;
    const buf = _malloc(len * 4);
    for (let i = 0; i < len; ++i) {
      const id = globalThis.__xsel2Dom.intern(doc_id, list[i]);
      HEAPU32[(buf >> 2) + i] = id;
    }
    return buf;
  } catch (e) {
    setValue(out_count, -1, 'i32');
    return 0;
  }
});
// clang-format on

} // namespace

NativeNodePtr BrowserDocHandle::intern(uint32_t node_id, NodeType type) {
  if (node_id == 0) {
    return nullptr;
  }
  if (auto it = id_map.find(node_id); it != id_map.end()) {
    return it->second;
  }
  nodes.push_back(BrowserNodeHandle{doc_id, node_id, type, false, {}, false, {}});
  NativeNodePtr ptr = &nodes.back();
  id_map.emplace(node_id, ptr);
  return ptr;
}

namespace bridge {

BrowserDocHandle *find_doc(uint32_t doc_id) noexcept {
  auto it = doc_registry().find(doc_id);
  return it != doc_registry().end() ? it->second : nullptr;
}

BrowserDocHandle *attach_dom(emscripten::val dom_node) {
  if (dom_node.isNull() || dom_node.isUndefined()) {
    throw lxml2::DocumentException("Cannot attach null/undefined DOM node.");
  }
  js_ensure_dom_registry();

  emscripten::val reg = emscripten::val::global("__xsel2Dom");
  const uint32_t doc_id = reg["nextDocId"].as<uint32_t>();
  reg.set("nextDocId", doc_id + 1);

  const int nt = dom_node["nodeType"].as<int>();
  emscripten::val js_doc =
      (nt == 9) ? dom_node : dom_node["ownerDocument"];
  emscripten::val js_root =
      (nt == 9) ? dom_node["documentElement"] : dom_node;
  if (js_root.isNull() || js_root.isUndefined()) {
    js_root = dom_node;
  }

  bool is_html = true;
  if (!js_doc.isNull() && !js_doc.isUndefined()) {
    emscripten::val ct = js_doc["contentType"];
    if (ct.isString()) {
      const std::string content_type = ct.as<std::string>();
      if (content_type.find("xml") != std::string::npos &&
          content_type.find("html") == std::string::npos) {
        is_html = false;
      }
    }
  }

  emscripten::val entry = emscripten::val::object();
  entry.set("doc", js_doc);
  entry.set("root", js_root);
  emscripten::val arr = emscripten::val::array();
  arr.call<void>("push", emscripten::val::null());
  entry.set("nodes", arr);
  entry.set("nodeToId", emscripten::val::global("WeakMap").new_());
  reg["docs"].call<void>("set", doc_id, entry);

  auto *handle = new BrowserDocHandle();
  handle->doc_id = doc_id;
  handle->is_html = is_html;
  doc_registry().emplace(doc_id, handle);

  if (!js_doc.isNull() && !js_doc.isUndefined()) {
    handle->doc_node = intern_js_node(handle, js_doc);
  }
  handle->root_node = intern_js_node(handle, js_root);
  if (handle->doc_node == nullptr) {
    handle->doc_node = handle->root_node;
  }
  return handle;
}

emscripten::val get_node_val(NativeNodePtr node) {
  if (node == nullptr) {
    return emscripten::val::null();
  }
  emscripten::val reg = emscripten::val::global("__xsel2Dom");
  if (reg.isUndefined() || reg.isNull()) {
    return emscripten::val::null();
  }
  return reg.call<emscripten::val>("get", node->doc_id, node->node_id);
}

emscripten::val get_doc_val(NativeDocPtr doc) {
  if (doc == nullptr) {
    return emscripten::val::null();
  }
  emscripten::val reg = emscripten::val::global("__xsel2Dom");
  if (reg.isUndefined() || reg.isNull()) {
    return emscripten::val::null();
  }
  emscripten::val entry = reg["docs"].call<emscripten::val>("get", doc->doc_id);
  if (entry.isUndefined() || entry.isNull()) {
    return emscripten::val::null();
  }
  return entry["doc"];
}

NativeNodePtr intern_js_node(BrowserDocHandle *doc, emscripten::val js_node) {
  if (doc == nullptr || js_node.isNull() || js_node.isUndefined()) {
    return nullptr;
  }
  emscripten::val reg = emscripten::val::global("__xsel2Dom");
  const uint32_t id = reg.call<uint32_t>("intern", doc->doc_id, js_node);
  if (id == 0) {
    return nullptr;
  }
  const int nt = js_node["nodeType"].as<int>();
  return doc->intern(id, map_dom_node_type(nt, doc->is_html));
}

std::vector<NativeNodePtr> query_selector_all(NativeNodePtr root,
                                              std::string_view css) {
  std::vector<NativeNodePtr> out;
  if (root == nullptr || css.empty()) {
    return out;
  }
  BrowserDocHandle *doc = find_doc(root->doc_id);
  if (doc == nullptr) {
    return out;
  }
  int count = 0;
  uint32_t *ids = js_query_selector_all(
      root->doc_id, root->node_id, css.data(), static_cast<int>(css.size()),
      &count);
  if (count < 0) {
    throw lxml2::InvalidSelectorException(std::string(css));
  }
  if (ids != nullptr) {
    out.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
      out.push_back(doc->intern(ids[i], NodeType::Element));
    }
    std::free(ids);
  }
  return out;
}

NativeNodePtr query_selector_first(NativeNodePtr root, std::string_view css) {
  if (root == nullptr || css.empty()) {
    return nullptr;
  }
  BrowserDocHandle *doc = find_doc(root->doc_id);
  if (doc == nullptr) {
    return nullptr;
  }
  int nt = 0;
  const uint32_t id = js_query_selector_first(
      root->doc_id, root->node_id, css.data(), static_cast<int>(css.size()),
      &nt);
  return doc->intern(id, map_dom_node_type(nt, doc->is_html));
}

bool matches_selector(NativeNodePtr node, std::string_view css) {
  if (node == nullptr || css.empty()) {
    return false;
  }
  return js_matches_selector(node->doc_id, node->node_id, css.data(),
                             static_cast<int>(css.size())) != 0;
}

NativeNodePtr closest_selector(NativeNodePtr node, std::string_view css) {
  if (node == nullptr || css.empty()) {
    return nullptr;
  }
  BrowserDocHandle *doc = find_doc(node->doc_id);
  if (doc == nullptr) {
    return nullptr;
  }
  int nt = 0;
  const uint32_t id = js_closest_selector(
      node->doc_id, node->node_id, css.data(), static_cast<int>(css.size()),
      &nt);
  return doc->intern(id, map_dom_node_type(nt, doc->is_html));
}

bool validate_selector(std::string_view css) {
  return js_validate_selector(css.data(), static_cast<int>(css.size())) != 0;
}

std::vector<std::pair<std::string, std::string>>
get_all_attributes(NativeNodePtr node) {
  std::vector<std::pair<std::string, std::string>> out;
  emscripten::val el = get_node_val(node);
  if (el.isNull() || el.isUndefined()) {
    return out;
  }
  emscripten::val attrs = el["attributes"];
  if (attrs.isNull() || attrs.isUndefined()) {
    return out;
  }
  const unsigned len = attrs["length"].as<unsigned>();
  out.reserve(len);
  for (unsigned i = 0; i < len; ++i) {
    emscripten::val a = attrs[i];
    out.emplace_back(a["name"].as<std::string>(), a["value"].as<std::string>());
  }
  return out;
}

} // namespace bridge

namespace dom {

void freeDoc(NativeDocPtr doc) noexcept {
  if (doc == nullptr) {
    return;
  }
  doc_registry().erase(doc->doc_id);
  js_free_doc(doc->doc_id);
  delete doc;
}

NativeNodePtr docAsNode(NativeDocPtr doc) noexcept {
  return doc != nullptr ? doc->doc_node : nullptr;
}

NativeNodePtr docRoot(NativeDocPtr doc) noexcept {
  return doc != nullptr ? doc->root_node : nullptr;
}

NativeDocPtr ownerDoc(NativeNodePtr node) noexcept {
  return node != nullptr ? bridge::find_doc(node->doc_id) : nullptr;
}

bool isHtmlDoc(NativeDocPtr doc) noexcept {
  return doc != nullptr ? doc->is_html : true;
}

NodeType nodeType(NativeNodePtr node) noexcept {
  if (node == nullptr) {
    return NodeType::Unknown;
  }
  return node->type;
}

std::string_view localName(NativeNodePtr node) noexcept {
  if (node == nullptr) {
    return {};
  }
  if (!node->has_local_name) {
    node->local_name =
        take_js_string(js_local_name(node->doc_id, node->node_id));
    node->has_local_name = true;
  }
  return node->local_name;
}

std::string tagName(NativeNodePtr node) {
  if (node == nullptr) {
    return {};
  }
  return take_js_string(js_tag_name(node->doc_id, node->node_id));
}

std::string prefix(NativeNodePtr node) {
  if (node == nullptr) {
    return {};
  }
  return take_js_string(js_prefix(node->doc_id, node->node_id));
}

std::string namespaceUri(NativeNodePtr node) {
  if (node == nullptr) {
    return {};
  }
  return take_js_string(js_namespace_uri(node->doc_id, node->node_id));
}

std::optional<std::string> getAttribute(NativeNodePtr node,
                                        std::string_view key) {
  if (node == nullptr || key.empty()) {
    return std::nullopt;
  }
  int found = 0;
  char *ptr = js_get_attribute(node->doc_id, node->node_id, key.data(),
                               static_cast<int>(key.size()), &found);
  if (found == 0) {
    if (ptr != nullptr) {
      std::free(ptr);
    }
    return std::nullopt;
  }
  return take_js_string(ptr);
}

bool hasAttribute(NativeNodePtr node, std::string_view key) {
  if (node == nullptr || key.empty()) {
    return false;
  }
  return js_has_attribute(node->doc_id, node->node_id, key.data(),
                          static_cast<int>(key.size())) != 0;
}

std::string_view textData(NativeNodePtr node) noexcept {
  if (node == nullptr) {
    return {};
  }
  if (!node->has_text_data) {
    node->text_data =
        take_js_string(js_text_data(node->doc_id, node->node_id));
    node->has_text_data = true;
  }
  return node->text_data;
}

std::string nodeContent(NativeNodePtr node) {
  if (node == nullptr) {
    return {};
  }
  return take_js_string(js_node_content(node->doc_id, node->node_id));
}

std::string outerHtml(NativeNodePtr node) {
  if (node == nullptr) {
    return {};
  }
  return take_js_string(js_outer_html(node->doc_id, node->node_id));
}

std::string innerHtml(NativeNodePtr node) {
  if (node == nullptr) {
    return {};
  }
  return take_js_string(js_inner_html(node->doc_id, node->node_id));
}

namespace {

NativeNodePtr wrap_rel(NativeNodePtr node,
                       uint32_t (*fn)(uint32_t, uint32_t, int *)) noexcept {
  if (node == nullptr) {
    return nullptr;
  }
  BrowserDocHandle *doc = bridge::find_doc(node->doc_id);
  if (doc == nullptr) {
    return nullptr;
  }
  int nt = 0;
  const uint32_t id = fn(node->doc_id, node->node_id, &nt);
  return doc->intern(id, map_dom_node_type(nt, doc->is_html));
}

} // namespace

NativeNodePtr parent(NativeNodePtr node) noexcept {
  return wrap_rel(node, &js_parent_node);
}

NativeNodePtr firstChild(NativeNodePtr node) noexcept {
  return wrap_rel(node, &js_first_child);
}

NativeNodePtr lastChild(NativeNodePtr node) noexcept {
  return wrap_rel(node, &js_last_child);
}

NativeNodePtr nextSibling(NativeNodePtr node) noexcept {
  return wrap_rel(node, &js_next_sibling);
}

NativeNodePtr prevSibling(NativeNodePtr node) noexcept {
  return wrap_rel(node, &js_prev_sibling);
}

} // namespace dom
} // namespace lxq
