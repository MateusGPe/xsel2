#include "scraper/js/dom_mut.hpp"
#include "scraper/js/js_session.hpp"
#include "scraper/js/quickjs_helpers.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <mutex>
#include <optional>
#include <quickjs.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace scraper::js {

namespace {

const char kBrowserShimsJs[] =
#include "scraper/js/browser_shims.inc"
    ;

struct SessionState {
  lxq::NativeDocPtr doc = nullptr;
  size_t mutation_count = 0;
#if !defined(LXQ_BACKEND_LEXBOR)
  std::vector<lxq::NativeNodePtr> unattached_nodes;
#endif
};

JSClassID g_node_class_id = 0;
JSClassID g_doc_class_id = 0;
std::once_flag g_classes_once;

void ensure_classes_registered(JSRuntime *rt) {
  std::call_once(g_classes_once, [rt]() {
    JS_NewClassID(rt, &g_node_class_id);
    JS_NewClassID(rt, &g_doc_class_id);
  });
  if (!JS_IsRegisteredClass(rt, g_node_class_id)) {
    static const JSClassDef kNodeDef = {"XselNode", nullptr, nullptr, nullptr,
                                        nullptr};
    JS_NewClass(rt, g_node_class_id, &kNodeDef);
  }
  if (!JS_IsRegisteredClass(rt, g_doc_class_id)) {
    static const JSClassDef kDocDef = {"XselDocument", nullptr, nullptr,
                                       nullptr, nullptr};
    JS_NewClass(rt, g_doc_class_id, &kDocDef);
  }
}

SessionState *get_state(JSContext *ctx) noexcept {
  return static_cast<SessionState *>(JS_GetContextOpaque(ctx));
}

lxq::NativeNodePtr unwrap_node(JSContext *ctx, JSValueConst val) noexcept {
  return static_cast<lxq::NativeNodePtr>(
      JS_GetOpaque2(ctx, val, g_node_class_id));
}

lxq::NativeDocPtr unwrap_doc(JSContext *ctx, JSValueConst val) noexcept {
  return static_cast<lxq::NativeDocPtr>(
      JS_GetOpaque2(ctx, val, g_doc_class_id));
}

JSValue wrap_node(JSContext *ctx, lxq::NativeNodePtr node) {
  if (node == nullptr) {
    return JS_NULL;
  }
  JSValue obj = JS_NewObjectClass(ctx, g_node_class_id);
  if (JS_IsException(obj)) {
    return obj;
  }
  JS_SetOpaque(obj, node);
  return obj;
}

JSValue wrap_opt_node(JSContext *ctx, const std::optional<Node> &opt) {
  return opt.has_value() ? wrap_node(ctx, opt->getRaw()) : JS_NULL;
}

JSValue wrap_query_result(JSContext *ctx, const QueryResult &qr) {
  JSValue arr = JS_NewArray(ctx);
  if (JS_IsException(arr)) {
    return arr;
  }
  uint32_t idx = 0;
  for (const auto &n : qr) {
    JS_DefinePropertyValueUint32(ctx, arr, idx++, wrap_node(ctx, n.getRaw()),
                                 JS_PROP_C_W_E);
  }
  return arr;
}

JSValue to_js_opt_str(JSContext *ctx, const std::optional<std::string> &opt) {
  if (!opt.has_value()) {
    return JS_NULL;
  }
  return JS_NewStringLen(ctx, opt->data(), opt->size());
}

JSValue to_js_str_or_empty(JSContext *ctx,
                           const std::optional<std::string> &opt) {
  if (!opt.has_value()) {
    return JS_NewString(ctx, "");
  }
  return JS_NewStringLen(ctx, opt->data(), opt->size());
}

// ── Templated DRY Node Property / Method Dispatchers ─────────────────────────

template <std::optional<std::string> (Node::*Method)() const>
JSValue node_str_getter(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  return to_js_str_or_empty(ctx, (Node(raw).*Method)());
}

template <std::optional<Node> (Node::*Method)() const>
JSValue node_opt_getter(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  return wrap_opt_node(ctx, (Node(raw).*Method)());
}

JSValue js_node_tag_name(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  auto tag = Node(raw).TagName().value_or(std::string{});
  std::transform(tag.begin(), tag.end(), tag.begin(), [](unsigned char c) {
    return static_cast<char>(std::toupper(c));
  });
  return JS_NewStringLen(ctx, tag.data(), tag.size());
}

JSValue js_node_class_name_get(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  return to_js_str_or_empty(ctx, Node(raw).Attribute("class"));
}

JSValue js_node_id_set(JSContext *ctx, JSValueConst this_val,
                       JSValueConst val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr s(ctx, val);
  if (!s) {
    return JS_EXCEPTION;
  }
  dom_mut::set_attribute(raw, "id", s.view());
  ++get_state(ctx)->mutation_count;
  return JS_UNDEFINED;
}

JSValue js_node_class_name_set(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr s(ctx, val);
  if (!s) {
    return JS_EXCEPTION;
  }
  dom_mut::set_attribute(raw, "class", s.view());
  ++get_state(ctx)->mutation_count;
  return JS_UNDEFINED;
}

JSValue js_node_text_content_set(JSContext *ctx, JSValueConst this_val,
                                 JSValueConst val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr s(ctx, val);
  if (!s) {
    return JS_EXCEPTION;
  }
  auto *st = get_state(ctx);
  dom_mut::set_text_content(st->doc, raw, s.view());
  ++st->mutation_count;
  return JS_UNDEFINED;
}

JSValue js_node_inner_html_set(JSContext *ctx, JSValueConst this_val,
                               JSValueConst val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr s(ctx, val);
  if (!s) {
    return JS_EXCEPTION;
  }
  auto *st = get_state(ctx);
  dom_mut::set_inner_html(st->doc, raw, s.view());
  ++st->mutation_count;
  return JS_UNDEFINED;
}

JSValue js_node_children(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  return wrap_query_result(ctx, Node(raw).Children());
}

JSValue js_node_attributes(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  JSValue obj = JS_NewObject(ctx);
  for (const auto &[k, v] : Node(raw).Attributes()) {
    JS_SetPropertyStr(ctx, obj, k.c_str(),
                      JS_NewStringLen(ctx, v.data(), v.size()));
  }
  return obj;
}

JSValue js_node_query_selector(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "querySelector requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr sel(ctx, argv[0]);
  if (!sel) {
    return JS_EXCEPTION;
  }
  try {
    return wrap_opt_node(ctx, Node(raw).FindFirst(sel.view()));
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
}

JSValue js_node_query_selector_all(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "querySelectorAll requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr sel(ctx, argv[0]);
  if (!sel) {
    return JS_EXCEPTION;
  }
  try {
    return wrap_query_result(ctx, Node(raw).Find(sel.view()));
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
}

#ifdef LXQ_HAS_XPATH3
JSValue xdm_to_js_array(JSContext *ctx, const lxml2::xpath::XdmValue &val) {
  JSValue arr = JS_NewArray(ctx);
  if (JS_IsException(arr)) {
    return arr;
  }
  uint32_t idx = 0;
  for (const auto &item : val.items()) {
    JSValue js_item = JS_UNDEFINED;
    if (item.isNode()) {
      const auto &nh = item.asNode();
      if (nh.isElement()) {
        js_item = wrap_node(ctx, nh.node);
      } else {
        const std::string s = nh.stringValue();
        js_item = JS_NewStringLen(ctx, s.data(), s.size());
      }
    } else {
      const std::string s = item.stringValue();
      js_item = JS_NewStringLen(ctx, s.data(), s.size());
    }
    JS_DefinePropertyValueUint32(ctx, arr, idx++, js_item, JS_PROP_C_W_E);
  }
  return arr;
}
#endif

JSValue js_node_xpath(JSContext *ctx, JSValueConst this_val, int argc,
                      JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "xpath requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr expr(ctx, argv[0]);
  if (!expr) {
    return JS_EXCEPTION;
  }
#ifdef LXQ_HAS_XPATH3
  try {
    return xdm_to_js_array(ctx, Node(raw).EvaluateXPath(expr.view()));
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
#else
  return JS_ThrowTypeError(ctx, "XPath support is disabled");
#endif
}

JSValue js_node_matches(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "matches requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr sel(ctx, argv[0]);
  if (!sel) {
    return JS_EXCEPTION;
  }
  try {
    return JS_NewBool(ctx, Node(raw).Matches(sel.view()) ? 1 : 0);
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
}

JSValue js_node_closest(JSContext *ctx, JSValueConst this_val, int argc,
                        JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "closest requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr sel(ctx, argv[0]);
  if (!sel) {
    return JS_EXCEPTION;
  }
  try {
    return wrap_opt_node(ctx, Node(raw).Closest(sel.view()));
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
}

JSValue js_node_get_attr(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "getAttribute requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr name(ctx, argv[0]);
  if (!name) {
    return JS_EXCEPTION;
  }
  return to_js_opt_str(ctx, Node(raw).Attribute(name.view()));
}

JSValue js_node_has_attr(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "hasAttribute requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr name(ctx, argv[0]);
  if (!name) {
    return JS_EXCEPTION;
  }
  return JS_NewBool(ctx, Node(raw).HasAttribute(name.view()) ? 1 : 0);
}

JSValue js_node_set_attr(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv) {
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "setAttribute requires 2 arguments");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr name(ctx, argv[0]);
  detail::JsStr val(ctx, argv[1]);
  if (!name || !val) {
    return JS_EXCEPTION;
  }
  dom_mut::set_attribute(raw, name.view(), val.view());
  ++get_state(ctx)->mutation_count;
  return JS_UNDEFINED;
}

JSValue js_node_remove_attr(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "removeAttribute requires 1 argument");
  }
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  detail::JsStr name(ctx, argv[0]);
  if (!name) {
    return JS_EXCEPTION;
  }
  dom_mut::remove_attribute(raw, name.view());
  ++get_state(ctx)->mutation_count;
  return JS_UNDEFINED;
}

JSValue js_node_append_child(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "appendChild requires 1 argument");
  }
  lxq::NativeNodePtr parent = unwrap_node(ctx, this_val);
  lxq::NativeNodePtr child = unwrap_node(ctx, argv[0]);
  if (!parent || !child) {
    return JS_EXCEPTION;
  }
  if (dom_mut::append_child(parent, child)) {
    auto *st = get_state(ctx);
    ++st->mutation_count;
#if !defined(LXQ_BACKEND_LEXBOR)
    auto &un = st->unattached_nodes;
    un.erase(std::remove(un.begin(), un.end(), child), un.end());
#endif
  }
  return JS_DupValue(ctx, argv[0]);
}

JSValue js_node_remove_child(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "removeChild requires 1 argument");
  }
  lxq::NativeNodePtr parent = unwrap_node(ctx, this_val);
  lxq::NativeNodePtr child = unwrap_node(ctx, argv[0]);
  if (!parent || !child) {
    return JS_EXCEPTION;
  }
  if (dom_mut::remove_child(parent, child)) {
    JS_SetOpaque(argv[0], nullptr);
    ++get_state(ctx)->mutation_count;
  }
  return JS_UNDEFINED;
}

JSValue js_node_remove(JSContext *ctx, JSValueConst this_val, int,
                       JSValueConst *) {
  lxq::NativeNodePtr raw = unwrap_node(ctx, this_val);
  if (!raw) {
    return JS_EXCEPTION;
  }
  if (dom_mut::remove_node(raw)) {
    JS_SetOpaque(this_val, nullptr);
    ++get_state(ctx)->mutation_count;
  }
  return JS_UNDEFINED;
}

const JSCFunctionListEntry kNodeProtoFuncs[] = {
    JS_CGETSET_DEF("tagName", js_node_tag_name, nullptr),
    JS_CGETSET_DEF("nodeName", js_node_tag_name, nullptr),
    JS_CGETSET_DEF("id", node_str_getter<&Node::Id>, js_node_id_set),
    JS_CGETSET_DEF("className", js_node_class_name_get, js_node_class_name_set),
    JS_CGETSET_DEF("textContent", node_str_getter<&Node::Text>,
                   js_node_text_content_set),
    JS_CGETSET_DEF("innerText", node_str_getter<&Node::OwnText>,
                   js_node_text_content_set),
    JS_CGETSET_DEF("innerHTML", node_str_getter<&Node::InnerHtml>,
                   js_node_inner_html_set),
    JS_CGETSET_DEF("outerHTML", node_str_getter<&Node::OuterHtml>, nullptr),
    JS_CGETSET_DEF("parentElement", node_opt_getter<&Node::ParentElement>,
                   nullptr),
    JS_CGETSET_DEF("firstElementChild",
                   node_opt_getter<&Node::FirstElementChild>, nullptr),
    JS_CGETSET_DEF("lastElementChild", node_opt_getter<&Node::LastElementChild>,
                   nullptr),
    JS_CGETSET_DEF("nextElementSibling", node_opt_getter<&Node::NextSibling>,
                   nullptr),
    JS_CGETSET_DEF("previousElementSibling",
                   node_opt_getter<&Node::PrevSibling>, nullptr),
    JS_CGETSET_DEF("children", js_node_children, nullptr),
    JS_CGETSET_DEF("attributes", js_node_attributes, nullptr),
    JS_CFUNC_DEF("querySelector", 1, js_node_query_selector),
    JS_CFUNC_DEF("querySelectorAll", 1, js_node_query_selector_all),
    JS_CFUNC_DEF("xpath", 1, js_node_xpath),
    JS_CFUNC_DEF("matches", 1, js_node_matches),
    JS_CFUNC_DEF("closest", 1, js_node_closest),
    JS_CFUNC_DEF("getAttribute", 1, js_node_get_attr),
    JS_CFUNC_DEF("hasAttribute", 1, js_node_has_attr),
    JS_CFUNC_DEF("setAttribute", 2, js_node_set_attr),
    JS_CFUNC_DEF("removeAttribute", 1, js_node_remove_attr),
    JS_CFUNC_DEF("appendChild", 1, js_node_append_child),
    JS_CFUNC_DEF("removeChild", 1, js_node_remove_child),
    JS_CFUNC_DEF("remove", 0, js_node_remove),
};

// ── Document Bindings ────────────────────────────────────────────────────────

lxq::NativeNodePtr doc_root_node(lxq::NativeDocPtr doc) noexcept {
  return doc ? lxq::dom::docRoot(doc) : nullptr;
}

JSValue js_doc_query_selector(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "querySelector requires 1 argument");
  }
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  lxq::NativeNodePtr root = doc_root_node(doc);
  if (!root) {
    return JS_NULL;
  }
  detail::JsStr sel(ctx, argv[0]);
  if (!sel) {
    return JS_EXCEPTION;
  }
  try {
    return wrap_opt_node(ctx, Node(root).FindFirst(sel.view()));
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
}

JSValue js_doc_query_selector_all(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "querySelectorAll requires 1 argument");
  }
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  lxq::NativeNodePtr root = doc_root_node(doc);
  if (!root) {
    return JS_NewArray(ctx);
  }
  detail::JsStr sel(ctx, argv[0]);
  if (!sel) {
    return JS_EXCEPTION;
  }
  try {
    return wrap_query_result(ctx, Node(root).Find(sel.view()));
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
}

JSValue js_doc_xpath(JSContext *ctx, JSValueConst this_val, int argc,
                     JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "xpath requires 1 argument");
  }
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  lxq::NativeNodePtr root = doc_root_node(doc);
  if (!root) {
    return JS_NewArray(ctx);
  }
  detail::JsStr expr(ctx, argv[0]);
  if (!expr) {
    return JS_EXCEPTION;
  }
#ifdef LXQ_HAS_XPATH3
  try {
    return xdm_to_js_array(ctx, Node(root).EvaluateXPath(expr.view()));
  } catch (const std::exception &e) {
    return JS_ThrowSyntaxError(ctx, "%s", e.what());
  }
#else
  return JS_ThrowTypeError(ctx, "XPath support is disabled");
#endif
}

JSValue js_doc_get_element_by_id(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "getElementById requires 1 argument");
  }
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  lxq::NativeNodePtr root = doc_root_node(doc);
  if (!root) {
    return JS_NULL;
  }
  detail::JsStr id(ctx, argv[0]);
  if (!id || id.view().empty()) {
    return JS_NULL;
  }
  std::string sel = "[id=\"";
  for (char c : id.view()) {
    if (c == '"' || c == '\\') {
      sel.push_back('\\');
    }
    sel.push_back(c);
  }
  sel.append("\"]");
  try {
    return wrap_opt_node(ctx, Node(root).FindFirst(sel));
  } catch (...) {
    return JS_NULL;
  }
}

JSValue js_doc_create_element(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "createElement requires 1 argument");
  }
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  if (!doc) {
    return JS_EXCEPTION;
  }
  detail::JsStr tag(ctx, argv[0]);
  if (!tag) {
    return JS_EXCEPTION;
  }
  lxq::NativeNodePtr el = dom_mut::create_element(doc, tag.view());
  if (!el) {
    return JS_ThrowTypeError(ctx, "Failed to create element");
  }
#if !defined(LXQ_BACKEND_LEXBOR)
  get_state(ctx)->unattached_nodes.push_back(el);
#endif
  return wrap_node(ctx, el);
}

JSValue js_doc_create_text_node(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "createTextNode requires 1 argument");
  }
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  if (!doc) {
    return JS_EXCEPTION;
  }
  detail::JsStr txt(ctx, argv[0]);
  if (!txt) {
    return JS_EXCEPTION;
  }
  lxq::NativeNodePtr node = dom_mut::create_text_node(doc, txt.view());
  if (!node) {
    return JS_ThrowTypeError(ctx, "Failed to create text node");
  }
#if !defined(LXQ_BACKEND_LEXBOR)
  get_state(ctx)->unattached_nodes.push_back(node);
#endif
  return wrap_node(ctx, node);
}

JSValue js_doc_element(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  return wrap_node(ctx, doc_root_node(doc));
}

JSValue js_doc_find_tag(JSContext *ctx, JSValueConst this_val,
                        std::string_view tag) {
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  lxq::NativeNodePtr root = doc_root_node(doc);
  if (!root) {
    return JS_NULL;
  }
  return wrap_opt_node(ctx, Node(root).FindFirst(tag));
}

JSValue js_doc_head(JSContext *ctx, JSValueConst this_val) {
  return js_doc_find_tag(ctx, this_val, "head");
}

JSValue js_doc_body(JSContext *ctx, JSValueConst this_val) {
  return js_doc_find_tag(ctx, this_val, "body");
}

JSValue js_doc_title_get(JSContext *ctx, JSValueConst this_val) {
  lxq::NativeDocPtr doc = unwrap_doc(ctx, this_val);
  lxq::NativeNodePtr root = doc_root_node(doc);
  if (!root) {
    return JS_NewString(ctx, "");
  }
  auto title = Node(root).FindFirst("title");
  if (!title.has_value()) {
    return JS_NewString(ctx, "");
  }
  return to_js_str_or_empty(ctx, title->Text());
}

const JSCFunctionListEntry kDocProtoFuncs[] = {
    JS_CGETSET_DEF("documentElement", js_doc_element, nullptr),
    JS_CGETSET_DEF("head", js_doc_head, nullptr),
    JS_CGETSET_DEF("body", js_doc_body, nullptr),
    JS_CGETSET_DEF("title", js_doc_title_get, nullptr),
    JS_CFUNC_DEF("querySelector", 1, js_doc_query_selector),
    JS_CFUNC_DEF("querySelectorAll", 1, js_doc_query_selector_all),
    JS_CFUNC_DEF("xpath", 1, js_doc_xpath),
    JS_CFUNC_DEF("getElementById", 1, js_doc_get_element_by_id),
    JS_CFUNC_DEF("createElement", 1, js_doc_create_element),
    JS_CFUNC_DEF("createTextNode", 1, js_doc_create_text_node),
};

// ── Interrupt & Session ──────────────────────────────────────────────────────

int interrupt_handler(JSContext *, void *opaque) {
  auto *deadline =
      static_cast<std::chrono::steady_clock::time_point *>(opaque);
  if (deadline != nullptr &&
      *deadline != std::chrono::steady_clock::time_point::max() &&
      std::chrono::steady_clock::now() >= *deadline) {
    return 1;
  }
  return 0;
}

class QuickJsSession final : public JsSession {
public:
  QuickJsSession(lxq::NativeDocPtr doc, const JsConfig &config)
      : config_(config) {
    state_.doc = doc;
    if (config_.limits.memory_limit_bytes > 0) {
      JS_SetMemoryLimit(rt_.rt, config_.limits.memory_limit_bytes);
    }
    if (config_.limits.max_stack_bytes > 0) {
      JS_SetMaxStackSize(rt_.rt, config_.limits.max_stack_bytes);
    }
    JS_SetInterruptHandler(rt_.rt, &interrupt_handler, &deadline_);
    JS_SetContextOpaque(ctx_.ctx, &state_);

    ensure_classes_registered(rt_.rt);

    JSValue node_proto = JS_NewObject(ctx_.ctx);
    JS_SetPropertyFunctionList(ctx_.ctx, node_proto, kNodeProtoFuncs,
                               std::size(kNodeProtoFuncs));
    JS_SetClassProto(ctx_.ctx, g_node_class_id, node_proto);

    JSValue doc_proto = JS_NewObject(ctx_.ctx);
    JS_SetPropertyFunctionList(ctx_.ctx, doc_proto, kDocProtoFuncs,
                               std::size(kDocProtoFuncs));
    JS_SetClassProto(ctx_.ctx, g_doc_class_id, doc_proto);

    detail::JsValueGuard global(ctx_.ctx, JS_GetGlobalObject(ctx_.ctx));
    JS_SetPropertyStr(ctx_.ctx, global.val, "window",
                      JS_DupValue(ctx_.ctx, global.val));
    JS_SetPropertyStr(ctx_.ctx, global.val, "self",
                      JS_DupValue(ctx_.ctx, global.val));

    if (doc != nullptr) {
      JSValue doc_obj = JS_NewObjectClass(ctx_.ctx, g_doc_class_id);
      JS_SetOpaque(doc_obj, doc);
      JS_SetPropertyStr(ctx_.ctx, global.val, "document", doc_obj);
    }

    if (config_.enable_browser_shims) {
      JS_SetPropertyStr(
          ctx_.ctx, global.val, "__XSEL_URL__",
          JS_NewStringLen(ctx_.ctx, config_.url.data(), config_.url.size()));
      detail::JsValueGuard shims_res(
          ctx_.ctx,
          JS_Eval(ctx_.ctx, kBrowserShimsJs, sizeof(kBrowserShimsJs) - 1,
                  "<browser_shims>", JS_EVAL_TYPE_GLOBAL));
      if (JS_IsException(shims_res.val)) {
        throw std::runtime_error(detail::format_js_exception(ctx_.ctx));
      }
    }
  }

  ~QuickJsSession() override {
#if !defined(LXQ_BACKEND_LEXBOR)
    for (lxq::NativeNodePtr n : state_.unattached_nodes) {
      if (n != nullptr) {
        xmlFreeNode(n);
      }
    }
#endif
  }

  JsEvalResult eval(std::string_view code, const JsEvalBindings &bindings,
                    std::string_view filename) override {
    set_deadline();
    struct DeadlineReset {
      std::chrono::steady_clock::time_point &d;
      ~DeadlineReset() { d = std::chrono::steady_clock::time_point::max(); }
    } reset{deadline_};

    detail::JsValueGuard global(ctx_.ctx, JS_GetGlobalObject(ctx_.ctx));
    bind_eval_context(global.val, bindings);

    const std::string fname(filename);
    const std::string code_str(code);
    detail::JsValueGuard res(
        ctx_.ctx,
        JS_Eval(ctx_.ctx, code_str.c_str(), code_str.size(), fname.c_str(),
                JS_EVAL_TYPE_GLOBAL));

    if (JS_IsException(res.val)) {
      throw std::runtime_error(detail::format_js_exception(ctx_.ctx));
    }

    JsEvalResult out;
    if (!JS_IsUndefined(res.val)) {
      out.has_value = true;
      out.value = detail::js_to_json(ctx_.ctx, res.val);
    }
    return out;
  }

  void flush_events() override {
    if (!config_.enable_browser_shims) {
      return;
    }
    (void)eval("if (typeof globalThis.__xsel_flush_events === 'function') "
               "globalThis.__xsel_flush_events();",
               {}, "<flush_events>");
  }

  size_t dom_mutation_count() const noexcept override {
    return state_.mutation_count;
  }

private:
  void set_deadline() noexcept {
    if (config_.limits.timeout_ms > 0) {
      deadline_ = std::chrono::steady_clock::now() +
                  std::chrono::milliseconds(config_.limits.timeout_ms);
    } else {
      deadline_ = std::chrono::steady_clock::time_point::max();
    }
  }

  void bind_eval_context(JSValueConst global, const JsEvalBindings &bindings) {
    if (bindings.node != nullptr) {
      JS_SetPropertyStr(ctx_.ctx, global, "node",
                        wrap_node(ctx_.ctx, bindings.node));
    }
    if (bindings.values != nullptr) {
      JSValue arr = JS_NewArray(ctx_.ctx);
      for (uint32_t i = 0; i < bindings.values->size(); ++i) {
        const auto &s = (*bindings.values)[i];
        JS_DefinePropertyValueUint32(
            ctx_.ctx, arr, i, JS_NewStringLen(ctx_.ctx, s.data(), s.size()),
            JS_PROP_C_W_E);
      }
      JS_SetPropertyStr(ctx_.ctx, global, "values", arr);
    }
    if (bindings.dict != nullptr) {
      JSValue d = detail::json_to_js(ctx_.ctx, *bindings.dict);
      JS_SetPropertyStr(ctx_.ctx, global, "dict", d);
    }
  }

  JsConfig config_;
  SessionState state_;
  std::chrono::steady_clock::time_point deadline_ =
      std::chrono::steady_clock::time_point::max();
  detail::JsRuntimeGuard rt_;
  detail::JsContextGuard ctx_{rt_.rt};
};

} // namespace

std::shared_ptr<JsSession> make_js_session(lxq::NativeDocPtr doc,
                                           const JsConfig &config) {
  return std::make_shared<QuickJsSession>(doc, config);
}

} // namespace scraper::js
