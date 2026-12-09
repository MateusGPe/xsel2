#include "scraper/js/quickjs_debug.hpp"
#include "scraper/js/quickjs_helpers.hpp"
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace scraper::js::qjs_debug {

namespace {

std::vector<std::string_view> split_dotted_path(std::string_view path) {
  std::vector<std::string_view> parts;
  size_t start = 0;
  while (start < path.size()) {
    size_t dot = path.find('.', start);
    if (dot == std::string_view::npos) {
      parts.push_back(path.substr(start));
      break;
    }
    if (dot > start) {
      parts.push_back(path.substr(start, dot - start));
    }
    start = dot + 1;
  }
  return parts;
}

/// Resolves parent object and leaf property name for a dotted path.
/// If `create_missing` is true, intermediate missing objects are created.
struct PathTarget {
  detail::JsValueGuard parent;
  std::string leaf;
};

PathTarget resolve_path(JSContext *ctx, std::string_view path,
                        bool create_missing) {
  auto parts = split_dotted_path(path);
  if (parts.empty()) {
    throw std::invalid_argument("Mock/spy path cannot be empty");
  }
  detail::JsValueGuard cur(ctx, JS_GetGlobalObject(ctx));
  // Allow optional leading "window." or "globalThis."
  size_t idx = 0;
  if (parts.size() > 1 &&
      (parts[0] == "window" || parts[0] == "globalThis" || parts[0] == "self")) {
    idx = 1;
  }
  for (; idx + 1 < parts.size(); ++idx) {
    std::string key(parts[idx]);
    JSValue next = JS_GetPropertyStr(ctx, cur.val, key.c_str());
    if (JS_IsException(next)) {
      throw std::runtime_error(detail::format_js_exception(ctx));
    }
    if (JS_IsUndefined(next) || JS_IsNull(next)) {
      JS_FreeValue(ctx, next);
      if (!create_missing) {
        throw std::runtime_error("Path segment not found: " + key);
      }
      next = JS_NewObject(ctx);
      JS_SetPropertyStr(ctx, cur.val, key.c_str(), JS_DupValue(ctx, next));
    } else if (!JS_IsObject(next)) {
      JS_FreeValue(ctx, next);
      throw std::runtime_error("Cannot traverse non-object path segment: " + key);
    }
    cur = detail::JsValueGuard(ctx, next);
  }
  return {std::move(cur), std::string(parts.back())};
}

void eval_void(JSContext *ctx, std::string_view code,
               const char *filename = "<quickjs_debug>") {
  std::string s(code);
  detail::JsValueGuard res(
      ctx, JS_Eval(ctx, s.c_str(), s.size(), filename, JS_EVAL_TYPE_GLOBAL));
  if (JS_IsException(res.val)) {
    throw std::runtime_error(detail::format_js_exception(ctx));
  }
}

JSValue call_js_helper(JSContext *ctx, const char *fn_name, int argc,
                       JSValueConst *argv) {
  detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
  detail::JsValueGuard fn(ctx, JS_GetPropertyStr(ctx, global.val, fn_name));
  if (!JS_IsFunction(ctx, fn.val)) {
    return JS_UNDEFINED;
  }
  return JS_Call(ctx, fn.val, global.val, argc, argv);
}

// Helper: evaluate a JS function expression `js_code` and wrap it with call
// recording if `__xsel_wrap_call` is available.
JSValue eval_and_maybe_wrap(JSContext *ctx, std::string_view path,
                            std::string_view js_code) {
  std::string expr = "(" + std::string(js_code) + ")";
  detail::JsValueGuard fn(
      ctx, JS_Eval(ctx, expr.c_str(), expr.size(), "<mock_fn>",
                   JS_EVAL_TYPE_GLOBAL));
  if (JS_IsException(fn.val)) {
    throw std::runtime_error(detail::format_js_exception(ctx));
  }
  if (!JS_IsFunction(ctx, fn.val)) {
    throw std::invalid_argument("mock_fn code did not evaluate to a function");
  }
  detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
  detail::JsValueGuard wrapper(
      ctx, JS_GetPropertyStr(ctx, global.val, "__xsel_wrap_call"));
  if (JS_IsFunction(ctx, wrapper.val)) {
    detail::JsValueGuard path_js(
        ctx, JS_NewStringLen(ctx, path.data(), path.size()));
    JSValueConst args[2] = {path_js.val, fn.val};
    JSValue wrapped = JS_Call(ctx, wrapper.val, global.val, 2, args);
    if (JS_IsException(wrapped)) {
      throw std::runtime_error(detail::format_js_exception(ctx));
    }
    return wrapped;
  }
  return fn.release();
}

JsDebugStore *store_from_func_data(JSContext *ctx, JSValueConst *func_data) {
  int64_t ptr = 0;
  if (JS_ToInt64(ctx, &ptr, func_data[0]) < 0 || ptr == 0) {
    return nullptr;
  }
  return reinterpret_cast<JsDebugStore *>(static_cast<intptr_t>(ptr));
}

jsoncons::json safe_js_to_json(JSContext *ctx, JSValueConst val) {
  if (JS_IsUndefined(val)) {
    return jsoncons::json::null();
  }
  try {
    return detail::js_to_json(ctx, val);
  } catch (...) {
    detail::JsStr s(ctx, val);
    return s ? jsoncons::json(std::string(s.ptr, s.len))
             : jsoncons::json("[unserializable]");
  }
}

void register_store_fn(JSContext *ctx, JSValueConst global, const char *name,
                       JSCFunctionData *fn, int argc, JsDebugStore &store) {
  JSValue data =
      JS_NewInt64(ctx, static_cast<int64_t>(reinterpret_cast<intptr_t>(&store)));
  JSValue cfn = JS_NewCFunctionData(ctx, fn, argc, 0, 1, &data);
  JS_FreeValue(ctx, data);
  JS_SetPropertyStr(ctx, global, name, cfn);
}

JSValue js_native_record_call(JSContext *ctx, JSValueConst, int argc,
                              JSValueConst *argv, int,
                              JSValueConst *func_data) {
  JsDebugStore *store = store_from_func_data(ctx, func_data);
  if (!store || argc < 5) {
    return JS_UNDEFINED;
  }
  JsCallRecord rec;
  detail::JsStr path_s(ctx, argv[0]);
  rec.path = path_s ? std::string(path_s.ptr, path_s.len) : "";
  rec.args = safe_js_to_json(ctx, argv[1]);
  rec.result = safe_js_to_json(ctx, argv[2]);
  rec.threw = JS_ToBool(ctx, argv[3]) > 0;
  if (rec.threw) {
    detail::JsStr err_s(ctx, argv[4]);
    rec.error = err_s ? std::string(err_s.ptr, err_s.len) : "Error";
  }
  store->record_call(std::move(rec));
  return JS_UNDEFINED;
}

JSValue js_native_record_console(JSContext *ctx, JSValueConst, int argc,
                                 JSValueConst *argv, int,
                                 JSValueConst *func_data) {
  JsDebugStore *store = store_from_func_data(ctx, func_data);
  if (!store || argc < 2) {
    return JS_UNDEFINED;
  }
  JsConsoleRecord rec;
  detail::JsStr lvl_s(ctx, argv[0]);
  rec.level = lvl_s ? std::string(lvl_s.ptr, lvl_s.len) : "log";
  rec.args = safe_js_to_json(ctx, argv[1]);
  if (store->config().echo_console_stderr) {
    std::cerr << "[xsel2:js:" << rec.level << "] " << rec.args.to_string()
              << "\n";
  }
  store->record_console(std::move(rec));
  return JS_UNDEFINED;
}

JSValue js_native_record_missing(JSContext *ctx, JSValueConst, int argc,
                                 JSValueConst *argv, int,
                                 JSValueConst *func_data) {
  JsDebugStore *store = store_from_func_data(ctx, func_data);
  if (!store || argc < 3) {
    return JS_UNDEFINED;
  }
  JsMissingAccessRecord rec;
  auto get_s = [&](int i) {
    detail::JsStr s(ctx, argv[i]);
    return s ? std::string(s.ptr, s.len) : std::string{};
  };
  rec.target = get_s(0);
  rec.property = get_s(1);
  rec.kind = get_s(2);
  if (argc >= 4 && !JS_IsUndefined(argv[3])) {
    rec.args = safe_js_to_json(ctx, argv[3]);
  }
  store->record_missing_access(std::move(rec));
  return JS_UNDEFINED;
}

JSValue js_native_record_needed_mock(JSContext *ctx, JSValueConst, int argc,
                                     JSValueConst *argv, int,
                                     JSValueConst *func_data) {
  JsDebugStore *store = store_from_func_data(ctx, func_data);
  if (!store || argc < 4) {
    return JS_UNDEFINED;
  }
  auto get_s = [&](int i) {
    detail::JsStr s(ctx, argv[i]);
    return s ? std::string(s.ptr, s.len) : std::string{};
  };
  JsNeededMockRecord rec;
  rec.kind = get_s(0);
  rec.target = get_s(1);
  rec.key = get_s(2);
  rec.path = get_s(3);
  if (argc >= 5 && !JS_IsUndefined(argv[4])) {
    rec.sample_args = safe_js_to_json(ctx, argv[4]);
  }
  store->record_needed_mock(std::move(rec));
  return JS_UNDEFINED;
}

JSValue js_native_debug_report(JSContext *ctx, JSValueConst, int,
                               JSValueConst *, int, JSValueConst *func_data) {
  JsDebugStore *store = store_from_func_data(ctx, func_data);
  if (!store) {
    return JS_UNDEFINED;
  }
  return detail::json_to_js(ctx, store->report().to_json());
}

JSValue js_native_debug_clear(JSContext *ctx, JSValueConst, int, JSValueConst *,
                              int, JSValueConst *func_data) {
  JsDebugStore *store = store_from_func_data(ctx, func_data);
  if (store) {
    store->clear();
  }
  return JS_UNDEFINED;
}

JSValue js_native_add_mocked_path(JSContext *ctx, JSValueConst, int argc,
                                  JSValueConst *argv, int,
                                  JSValueConst *func_data) {
  JsDebugStore *store = store_from_func_data(ctx, func_data);
  if (store && argc >= 1) {
    detail::JsStr s(ctx, argv[0]);
    if (s) {
      store->add_mocked_path(std::string(s.ptr, s.len));
    }
  }
  return JS_UNDEFINED;
}

} // namespace

void ensure_call_wrapper(JSContext *ctx, JsDebugStore &store);

void apply_mock_spec(JSContext *ctx, JsDebugStore &store,
                     const JsMockSpec &spec) {
  std::visit(
      [&](const auto &s) {
        using T = std::decay_t<decltype(s)>;
        if constexpr (std::is_same_v<T, MockValueSpec>) {
          auto target = resolve_path(ctx, s.path, true);
          JSValue val = detail::json_to_js(ctx, s.value);
          if (JS_IsException(val) ||
              JS_SetPropertyStr(ctx, target.parent.val, target.leaf.c_str(),
                                val) < 0) {
            throw std::runtime_error(detail::format_js_exception(ctx));
          }
          store.add_mocked_path(s.path);
        } else if constexpr (std::is_same_v<T, MockFnSpec>) {
          auto target = resolve_path(ctx, s.path, true);
          JSValue fn = eval_and_maybe_wrap(ctx, s.path, s.js_code);
          JS_SetPropertyStr(ctx, target.parent.val, target.leaf.c_str(), fn);
          store.add_mocked_path(s.path);
        } else if constexpr (std::is_same_v<T, MockFnReturnSpec>) {
          auto target = resolve_path(ctx, s.path, true);
          std::string code = "() => (" + s.value.to_string() + ")";
          JSValue fn = eval_and_maybe_wrap(ctx, s.path, code);
          JS_SetPropertyStr(ctx, target.parent.val, target.leaf.c_str(), fn);
          store.add_mocked_path(s.path);
        } else if constexpr (std::is_same_v<T, MockFetchSpec>) {
          detail::JsValueGuard pat(
              ctx, JS_NewStringLen(ctx, s.url_pattern.data(),
                                   s.url_pattern.size()));
          detail::JsValueGuard status(ctx, JS_NewInt32(ctx, s.status));
          detail::JsValueGuard body(
              ctx, JS_NewStringLen(ctx, s.body.data(), s.body.size()));
          detail::JsValueGuard headers(ctx, detail::json_to_js(ctx, s.headers));
          JSValueConst args[4] = {pat.val, status.val, body.val, headers.val};
          detail::JsValueGuard res(
              ctx, call_js_helper(ctx, "__xsel_add_fetch_mock", 4, args));
          if (JS_IsException(res.val)) {
            throw std::runtime_error(detail::format_js_exception(ctx));
          }
          store.add_mocked_path("fetch:" + s.url_pattern);
        } else if constexpr (std::is_same_v<T, MockStorageSpec>) {
          detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
          detail::JsValueGuard storage(
              ctx, JS_GetPropertyStr(ctx, global.val, s.kind.c_str()));
          if (!JS_IsObject(storage.val)) {
            throw std::runtime_error("Unknown storage object: " + s.kind);
          }
          detail::JsValueGuard k(
              ctx, JS_NewStringLen(ctx, s.key.data(), s.key.size()));
          detail::JsValueGuard v(
              ctx, JS_NewStringLen(ctx, s.value.data(), s.value.size()));
          detail::JsValueGuard set_fn(
              ctx, JS_GetPropertyStr(ctx, storage.val, "setItem"));
          JSValueConst args[2] = {k.val, v.val};
          detail::JsValueGuard r(
              ctx, JS_Call(ctx, set_fn.val, storage.val, 2, args));
          if (JS_IsException(r.val)) {
            throw std::runtime_error(detail::format_js_exception(ctx));
          }
          store.add_mocked_path(s.kind + "." + s.key);
        } else if constexpr (std::is_same_v<T, MockMatchMediaSpec>) {
          detail::JsValueGuard q(
              ctx, JS_NewStringLen(ctx, s.query.data(), s.query.size()));
          detail::JsValueGuard m(ctx, JS_NewBool(ctx, s.matches ? 1 : 0));
          JSValueConst args[2] = {q.val, m.val};
          detail::JsValueGuard r(
              ctx, call_js_helper(ctx, "__xsel_add_media_mock", 2, args));
          if (JS_IsException(r.val)) {
            throw std::runtime_error(detail::format_js_exception(ctx));
          }
          store.add_mocked_path("matchMedia:" + s.query);
        } else if constexpr (std::is_same_v<T, MockNowSpec>) {
          detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
          JS_SetPropertyStr(ctx, global.val, "__xsel_mock_now",
                            JS_NewFloat64(ctx, s.epoch_ms));
          store.add_mocked_path("Date.now");
        }
      },
      spec);
}

void install_spy(JSContext *ctx, JsDebugStore &store, std::string_view path) {
  ensure_call_wrapper(ctx, store);
  auto target = resolve_path(ctx, path, false);
  detail::JsValueGuard orig(
      ctx, JS_GetPropertyStr(ctx, target.parent.val, target.leaf.c_str()));
  if (!JS_IsFunction(ctx, orig.val)) {
    throw std::runtime_error("Cannot spy non-function path: " +
                             std::string(path));
  }
  detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
  detail::JsValueGuard wrapper(
      ctx, JS_GetPropertyStr(ctx, global.val, "__xsel_wrap_call"));
  if (!JS_IsFunction(ctx, wrapper.val)) {
    throw std::runtime_error(
        "Debug call wrapper not installed; enable debug.enabled or trace_calls");
  }
  detail::JsValueGuard path_js(
      ctx, JS_NewStringLen(ctx, path.data(), path.size()));
  JSValueConst args[2] = {path_js.val, orig.val};
  JSValue wrapped = JS_Call(ctx, wrapper.val, global.val, 2, args);
  if (JS_IsException(wrapped)) {
    throw std::runtime_error(detail::format_js_exception(ctx));
  }
  JS_SetPropertyStr(ctx, target.parent.val, target.leaf.c_str(), wrapped);
}

void install_debug_runtime(JSContext *ctx, JsDebugStore &store) {
  const JsDebugConfig &cfg = store.config();
  if (!cfg.enabled && !cfg.trace_calls && !cfg.capture_console &&
      !cfg.trace_dom_mutations && !cfg.trace_missing_access) {
    return;
  }

  detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
  ensure_call_wrapper(ctx, store);
  register_store_fn(ctx, global.val, "__xsel_native_record_console",
                    &js_native_record_console, 2, store);
  register_store_fn(ctx, global.val, "__xsel_native_record_missing",
                    &js_native_record_missing, 4, store);
  register_store_fn(ctx, global.val, "__xsel_native_record_needed_mock",
                    &js_native_record_needed_mock, 5, store);
  register_store_fn(ctx, global.val, "__xsel_native_debug_report",
                    &js_native_debug_report, 0, store);
  register_store_fn(ctx, global.val, "__xsel_native_debug_clear",
                    &js_native_debug_clear, 0, store);
  register_store_fn(ctx, global.val, "__xsel_native_add_mocked_path",
                    &js_native_add_mocked_path, 1, store);

  if (cfg.capture_console) {
    eval_void(ctx, R"JS(
      (function(global) {
        const levels = ["log", "warn", "error", "info", "debug"];
        if (!global.console) global.console = {};
        for (const lvl of levels) {
          global.console[lvl] = function(...args) {
            global.__xsel_native_record_console(lvl, args);
          };
        }
      })(globalThis);
    )JS",
              "<debug_console>");
  }

  if (cfg.trace_calls) {
    static constexpr const char *kShimPaths[] = {
        "fetch",
        "setTimeout",
        "setInterval",
        "requestAnimationFrame",
        "matchMedia",
        "getComputedStyle",
        "localStorage.getItem",
        "localStorage.setItem",
        "localStorage.removeItem",
        "sessionStorage.getItem",
        "sessionStorage.setItem",
        "sessionStorage.removeItem",
        "document.querySelector",
        "document.querySelectorAll",
        "document.getElementById",
        "document.getElementsByTagName",
        "document.getElementsByClassName",
        "history.pushState",
        "performance.now",
    };
    for (const char *p : kShimPaths) {
      try {
        install_spy(ctx, store, p);
      } catch (...) {
        // Shim may be absent when enable_browser_shims == false or doc == null.
      }
    }
  }

  if (cfg.trace_missing_access) {
    const char *mode_str = "log";
    if (cfg.missing_access_mode == MissingAccessMode::AutoStub) {
      mode_str = "stub";
    } else if (cfg.missing_access_mode == MissingAccessMode::StrictThrow) {
      mode_str = "strict";
    }
    JS_SetPropertyStr(ctx, global.val, "__xsel_missing_mode",
                      JS_NewString(ctx, mode_str));
    eval_void(ctx, R"JS(
      (function(global) {
        const SKIP = new Set([
          "then", "toJSON", "valueOf", "toString", "constructor", "prototype",
          "$$typeof", "nodeType", "__xsel_target__"
        ]);
        function makeAutoStub(label, prop) {
          const fn = function(...args) {
            global.__xsel_native_record_missing(label, prop, "call", args);
            return makeAutoStub(label + "." + prop + "()", "");
          };
          return new Proxy(fn, {
            get(t, k) {
              if (typeof k === "symbol" || k === "then" || k === "toJSON") return undefined;
              if (k === "valueOf") return () => 0;
              if (k === "toString") return () => "";
              return makeAutoStub(label + "." + prop, String(k));
            }
          });
        }
        global.__xsel_make_missing_proxy = function(target, label, bindMethods) {
          if (!target || (typeof target !== "object" && typeof target !== "function")) {
            return target;
          }
          const mode = global.__xsel_missing_mode || "log";
          return new Proxy(target, {
            get(t, prop) {
              if (prop === "__xsel_target__") return t;
              if (typeof prop === "symbol") return Reflect.get(t, prop, t);
              const key = String(prop);
              if (key.startsWith("__xsel_") || SKIP.has(key)) {
                const v = Reflect.get(t, prop, t);
                return bindMethods && typeof v === "function" ? v.bind(t) : v;
              }
              const val = Reflect.get(t, prop, t);
              if (val !== undefined) {
                return bindMethods && typeof val === "function" ? val.bind(t) : val;
              }
              if (mode === "strict") {
                global.__xsel_native_record_missing(label, key, "read");
                throw new TypeError("Missing property access: " + label + "." + key);
              }
              if (mode === "stub") {
                global.__xsel_native_record_missing(label, key, "read");
                return makeAutoStub(label, key);
              }
              global.__xsel_native_record_missing(label, key, "read");
              return undefined;
            }
          });
        };
        global.window = global.__xsel_make_missing_proxy(global, "window", false);
        if (global.navigator) {
          global.navigator = global.__xsel_make_missing_proxy(global.navigator, "navigator", false);
        }
        if (global.document) {
          global.document = global.__xsel_make_missing_proxy(global.document, "document", true);
        }
      })(globalThis);
    )JS",
              "<debug_missing_proxy>");
  }

  if (cfg.enabled) {
    eval_void(ctx, R"JS(
      (function(global) {
        function setDotted(path, val) {
          const parts = String(path).split(".").filter(Boolean);
          if (parts.length === 0) return;
          let idx = 0;
          if (parts.length > 1 && (parts[0] === "window" || parts[0] === "globalThis" || parts[0] === "self")) {
            idx = 1;
          }
          let cur = global;
          for (; idx + 1 < parts.length; ++idx) {
            const k = parts[idx];
            if (cur[k] == null || typeof cur[k] !== "object") cur[k] = {};
            cur = cur[k];
          }
          cur[parts[parts.length - 1]] = val;
        }
        function getDottedParent(path) {
          const parts = String(path).split(".").filter(Boolean);
          if (parts.length === 0) return [null, ""];
          let idx = 0;
          if (parts.length > 1 && (parts[0] === "window" || parts[0] === "globalThis" || parts[0] === "self")) {
            idx = 1;
          }
          let cur = global;
          for (; idx + 1 < parts.length; ++idx) {
            cur = cur[parts[idx]];
            if (cur == null) return [null, ""];
          }
          return [cur, parts[parts.length - 1]];
        }
        global.__xsel_debug__ = {
          report() { return global.__xsel_native_debug_report(); },
          calls(path) {
            const all = global.__xsel_native_debug_report().calls;
            return path ? all.filter((c) => c.path === path) : all;
          },
          mutations() { return global.__xsel_native_debug_report().mutations; },
          missing() { return global.__xsel_native_debug_report().missing_accesses; },
          console() { return global.__xsel_native_debug_report().console_logs; },
          mockValue(path, val) {
            setDotted(path, val);
            global.__xsel_native_add_mocked_path(String(path));
          },
          mockFn(path, fn) {
            const wrapped = global.__xsel_wrap_call(String(path), fn);
            setDotted(path, wrapped);
            global.__xsel_native_add_mocked_path(String(path));
          },
          spy(path) {
            const [p, k] = getDottedParent(path);
            if (p && typeof p[k] === "function") {
              p[k] = global.__xsel_wrap_call(String(path), p[k]);
            }
          },
          clear() { global.__xsel_native_debug_clear(); }
        };
      })(globalThis);
    )JS",
              "<xsel_debug_helper>");
  }
}

JSValue maybe_wrap_node_proxy(JSContext *ctx, JsDebugStore &store,
                              JSValue node_val) {
  if (!store.config().trace_missing_access || JS_IsNull(node_val) ||
      JS_IsUndefined(node_val) || JS_IsException(node_val)) {
    return node_val;
  }
  detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
  detail::JsValueGuard maker(
      ctx, JS_GetPropertyStr(ctx, global.val, "__xsel_make_missing_proxy"));
  if (!JS_IsFunction(ctx, maker.val)) {
    return node_val;
  }
  detail::JsValueGuard label(ctx, JS_NewString(ctx, "node"));
  detail::JsValueGuard bind_flag(ctx, JS_NewBool(ctx, 1));
  JSValueConst args[3] = {node_val, label.val, bind_flag.val};
  JSValue proxied = JS_Call(ctx, maker.val, global.val, 3, args);
  JS_FreeValue(ctx, node_val);
  return proxied;
}

void record_dom_mutation(JSContext *ctx, JsDebugStore &store,
                         std::string_view op, std::string_view target_desc,
                         std::string_view name, std::string_view old_val,
                         std::string_view new_val) {
  if (!store.config().trace_dom_mutations) {
    return;
  }
  JsDomMutationRecord rec;
  rec.op = std::string(op);
  rec.target = std::string(target_desc);
  rec.name = std::string(name);
  rec.old_value = std::string(old_val);
  rec.new_value = std::string(new_val);
  store.record_mutation(rec);

  if (ctx != nullptr) {
    detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
    detail::JsValueGuard notify(
        ctx, JS_GetPropertyStr(ctx, global.val, "__xsel_notify_mutation"));
    if (JS_IsFunction(ctx, notify.val)) {
      detail::JsValueGuard js_rec(ctx, JS_NewObject(ctx));
      auto set_str = [&](const char *k, std::string_view v) {
        JS_SetPropertyStr(ctx, js_rec.val, k,
                          JS_NewStringLen(ctx, v.data(), v.size()));
      };
      set_str("op", op);
      set_str("target", target_desc);
      set_str("name", name);
      set_str("old_value", old_val);
      set_str("new_value", new_val);
      JSValueConst args[1] = {js_rec.val};
      detail::JsValueGuard res(
          ctx, JS_Call(ctx, notify.val, global.val, 1, args));
      if (JS_IsException(res.val)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
      }
    }
  }
}

void ensure_call_wrapper(JSContext *ctx, JsDebugStore &store) {
  detail::JsValueGuard global(ctx, JS_GetGlobalObject(ctx));
  detail::JsValueGuard existing(
      ctx, JS_GetPropertyStr(ctx, global.val, "__xsel_wrap_call"));
  if (JS_IsFunction(ctx, existing.val)) {
    return;
  }
  register_store_fn(ctx, global.val, "__xsel_native_record_call",
                    &js_native_record_call, 5, store);
  eval_void(ctx, R"JS(
    (function(global) {
      if (typeof global.__xsel_wrap_call !== "function") {
        global.__xsel_wrap_call = function(path, origFn) {
          if (typeof origFn !== "function") return origFn;
          if (origFn.__xsel_spied) return origFn;
          const wrapped = function(...args) {
            try {
              const res = origFn.apply(this, args);
              global.__xsel_native_record_call(path, args, res, false, "");
              return res;
            } catch (err) {
              const msg = err && err.message ? String(err.message) : String(err);
        global.__xsel_native_record_call(path, args, undefined, true, msg);
        throw err;
      }
    };
    wrapped.__xsel_spied = true;
    return wrapped;
  };
}
    })(globalThis);
  )JS",
            "<debug_call_wrapper>");
}

void record_eval_error(JsDebugStore &store, std::string_view err_msg) {
  // QuickJS formats ReferenceError as: "ReferenceError: 'foo' is not defined"
  constexpr std::string_view kRefPrefix = "ReferenceError: ";
  size_t pos = err_msg.find(kRefPrefix);
  if (pos != std::string_view::npos) {
    std::string_view rest = err_msg.substr(pos + kRefPrefix.size());
    std::string sym;
    if (!rest.empty() && rest.front() == '\'') {
      size_t end_q = rest.find('\'', 1);
      if (end_q != std::string_view::npos) {
        sym = std::string(rest.substr(1, end_q - 1));
      }
    } else {
      size_t sp = rest.find(' ');
      sym = std::string(sp == std::string_view::npos ? rest : rest.substr(0, sp));
    }
    if (!sym.empty()) {
      JsNeededMockRecord rec;
      rec.kind = "global_error";
      rec.target = "globalThis";
      rec.key = sym;
      rec.path = "window." + sym;
      store.record_needed_mock(std::move(rec));
      return;
    }
  }
  constexpr std::string_view kTypePrefix = "TypeError: ";
  if (err_msg.find(kTypePrefix) != std::string_view::npos) {
    size_t nl = err_msg.find('\n');
    std::string first_line(
        nl == std::string_view::npos ? err_msg : err_msg.substr(0, nl));
    JsNeededMockRecord rec;
    rec.kind = "global_error";
    rec.target = "globalThis";
    rec.key = first_line;
    rec.path = "window";
    store.record_needed_mock(std::move(rec));
  }
}

JsShimState collect_shim_state(JSContext *ctx) {
  JsShimState state;
  if (ctx == nullptr) {
    return state;
  }
  detail::JsValueGuard raw(ctx, call_js_helper(ctx, "__xsel_get_shim_state", 0, nullptr));
  if (JS_IsException(raw.val)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return state;
  }
  if (JS_IsUndefined(raw.val) || JS_IsNull(raw.val)) {
    return state;
  }
  jsoncons::json j = safe_js_to_json(ctx, raw.val);
  if (!j.is_object()) {
    return state;
  }

  auto read_str_map = [](const jsoncons::json &src,
                         std::map<std::string, std::string> &dst) {
    if (!src.is_object()) return;
    for (const auto &kv : src.object_range()) {
      dst[std::string(kv.key())] = kv.value().is_string()
                                       ? kv.value().as<std::string>()
                                       : kv.value().to_string();
    }
  };

  for (const auto &kv : j.object_range()) {
    std::string_view k = kv.key();
    const jsoncons::json &v = kv.value();
    if (k == "local_storage") {
      read_str_map(v, state.local_storage);
    } else if (k == "session_storage") {
      read_str_map(v, state.session_storage);
    } else if (k == "cookies") {
      read_str_map(v, state.cookies);
    } else if (k == "location_href" && v.is_string()) {
      state.location_href = v.as<std::string>();
    } else if (k == "history" && v.is_object()) {
      if (v.contains("length") && v["length"].is_number()) {
        state.history_length = v["length"].as<int>();
      }
      if (v.contains("state")) {
        state.history_state = v["state"];
      }
    } else if (k == "fetch_requests" && v.is_array()) {
      for (const auto &item : v.array_range()) {
        if (!item.is_object()) continue;
        JsFetchRequestRecord r;
        if (item.contains("url") && item["url"].is_string()) r.url = item["url"].as<std::string>();
        if (item.contains("method") && item["method"].is_string()) r.method = item["method"].as<std::string>();
        if (item.contains("headers") && item["headers"].is_object()) r.headers = item["headers"];
        if (item.contains("body") && item["body"].is_string()) r.body = item["body"].as<std::string>();
        if (item.contains("matched") && item["matched"].is_bool()) r.matched = item["matched"].as<bool>();
        state.fetch_requests.push_back(std::move(r));
      }
    } else if (k == "beacons" && v.is_array()) {
      for (const auto &item : v.array_range()) {
        if (!item.is_object()) continue;
        JsBeaconRecord r;
        if (item.contains("url") && item["url"].is_string()) r.url = item["url"].as<std::string>();
        if (item.contains("data") && item["data"].is_string()) r.data = item["data"].as<std::string>();
        state.beacons.push_back(std::move(r));
      }
    } else if (k == "performance_entries" && v.is_array()) {
      state.performance_entries = v;
    } else if (k == "window_globals" && v.is_object()) {
      state.window_globals = v;
    } else {
      state.extra[std::string(k)] = v;
    }
  }
  return state;
}

} // namespace scraper::js::qjs_debug
