#pragma once

#include "scraper/js/js_debug.hpp"
#include "scraper/js/js_session.hpp"
#include <quickjs.h>
#include <string>
#include <string_view>

namespace scraper::js::qjs_debug {

/// Applies a data-driven JsMockSpec to a QuickJS context and records the path.
void apply_mock_spec(JSContext *ctx, JsDebugStore &store,
                     const JsMockSpec &spec);

/// Wraps an existing function at `path` to record calls into `store`.
void install_spy(JSContext *ctx, JsDebugStore &store, std::string_view path);

/// Installs `__xsel_debug__`, console hooks, and missing-access proxies on
/// globalThis/document/navigator according to `store.config()`.
void install_debug_runtime(JSContext *ctx, JsDebugStore &store);

/// Wraps a newly created `XselNode` JSValue in a missing-access Proxy if enabled.
JSValue maybe_wrap_node_proxy(JSContext *ctx, JsDebugStore &store,
                              JSValue node_val);

/// Records a DOM mutation if `trace_dom_mutations` is enabled and notifies JS
/// MutationObservers when active.
void record_dom_mutation(JSContext *ctx, JsDebugStore &store,
                         std::string_view op, std::string_view target_desc,
                         std::string_view name = {},
                         std::string_view old_val = {},
                         std::string_view new_val = {});

/// Parses an uncaught JS eval/job exception (e.g. ReferenceError) into `needed_mocks`.
void record_eval_error(JsDebugStore &store, std::string_view err_msg);

/// Collects a JsShimState snapshot from `globalThis.__xsel_get_shim_state()`.
[[nodiscard]] JsShimState collect_shim_state(JSContext *ctx);

} // namespace scraper::js::qjs_debug
