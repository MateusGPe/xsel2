#pragma once

#include "scraper/js/js_debug.hpp"
#include <absl/container/flat_hash_map.h>
#include <cstddef>
#include <lxml2-query.h>
#include <quickjs.h>
#include <vector>

namespace scraper::js::qjs_dom {

struct SessionState {
  lxq::NativeDocPtr doc = nullptr;
  size_t mutation_count = 0;
  JsDebugStore debug_store;
  absl::flat_hash_map<lxq::NativeNodePtr, JSValue> node_wrappers;
#if !defined(LXQ_BACKEND_LEXBOR)
  std::vector<lxq::NativeNodePtr> unattached_nodes;
#endif
};

void register_dom_bindings(JSRuntime *rt, JSContext *ctx, lxq::NativeDocPtr doc,
                           JSValue global);

JSValue wrap_node(JSContext *ctx, lxq::NativeNodePtr node);

} // namespace scraper::js::qjs_dom
