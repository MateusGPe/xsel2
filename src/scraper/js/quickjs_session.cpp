#include "scraper/js/dom_mut.hpp"
#include "scraper/js/js_session.hpp"
#include "scraper/js/quickjs_dom_bindings.hpp"
#include "scraper/js/quickjs_debug.hpp"
#include "scraper/js/quickjs_helpers.hpp"
#include <absl/container/flat_hash_map.h>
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

std::string assemble_browser_shims_js() {
  std::string s = "(function(global) {\n\"use strict\";\n";
  s +=
#include "scraper/js/shims/00_core.inc"
      ;
  s +=
#include "scraper/js/shims/10_url.inc"
      ;
  s +=
#include "scraper/js/shims/20_encoding_crypto.inc"
      ;
  s +=
#include "scraper/js/shims/30_storage_bom.inc"
      ;
  s +=
#include "scraper/js/shims/40_dom.inc"
      ;
  s +=
#include "scraper/js/shims/50_events_timers.inc"
      ;
  s +=
#include "scraper/js/shims/60_fetch_observers.inc"
      ;
  s +=
#include "scraper/js/browser_shims.inc"
      ;
  s += "\n})(globalThis);\n";
  return s;
}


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

const std::vector<uint8_t> &get_compiled_browser_shims() {
  static const std::vector<uint8_t> kBytecode = []() {
    const std::string shims_src = assemble_browser_shims_js();
    detail::JsRuntimeGuard rt;
    detail::JsContextGuard ctx(rt.rt);
    detail::JsValueGuard compiled(
        ctx.ctx, JS_Eval(ctx.ctx, shims_src.data(), shims_src.size(),
                         "<browser_shims>",
                         JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY));
    if (JS_IsException(compiled.val)) {
      throw std::runtime_error(detail::format_js_exception(ctx.ctx));
    }
    size_t len = 0;
    uint8_t *buf =
        JS_WriteObject(ctx.ctx, &len, compiled.val, JS_WRITE_OBJ_BYTECODE);
    if (buf == nullptr) {
      throw std::runtime_error("Failed to serialize browser_shims bytecode");
    }
    std::vector<uint8_t> out(buf, buf + len);
    js_free(ctx.ctx, buf);
    return out;
  }();
  return kBytecode;
}

class QuickJsSession final : public JsSession {
public:
  QuickJsSession(lxq::NativeDocPtr doc, const JsConfig &config)
      : config_(config) {
    state_.doc = doc;
    state_.debug_store.set_config(config_.debug);
    state_.debug_store.set_sink(config_.trace_sink);
    if (config_.limits.memory_limit_bytes > 0) {
      JS_SetMemoryLimit(rt_.rt, config_.limits.memory_limit_bytes);
    }
    if (config_.limits.max_stack_bytes > 0) {
      JS_SetMaxStackSize(rt_.rt, config_.limits.max_stack_bytes);
    }
    JS_SetInterruptHandler(rt_.rt, &interrupt_handler, &deadline_);
    JS_SetRuntimeOpaque(rt_.rt, &state_);
    JS_SetContextOpaque(ctx_.ctx, &state_);

    detail::JsValueGuard global(ctx_.ctx, JS_GetGlobalObject(ctx_.ctx));
    JS_SetPropertyStr(ctx_.ctx, global.val, "window",
                      JS_DupValue(ctx_.ctx, global.val));
    JS_SetPropertyStr(ctx_.ctx, global.val, "self",
                      JS_DupValue(ctx_.ctx, global.val));
    qjs_dom::register_dom_bindings(rt_.rt, ctx_.ctx, doc, global.val);

    if (config_.enable_browser_shims) {
      JS_SetPropertyStr(
          ctx_.ctx, global.val, "__XSEL_URL__",
          JS_NewStringLen(ctx_.ctx, config_.url.data(), config_.url.size()));
      const jsoncons::json shim_json = shim_config_to_json(config_.shims);
      JS_SetPropertyStr(ctx_.ctx, global.val, "__XSEL_SHIM_CONFIG__",
                        detail::json_to_js(ctx_.ctx, shim_json));
      const auto &bytecode = get_compiled_browser_shims();
      detail::JsValueGuard fn(
          ctx_.ctx, JS_ReadObject(ctx_.ctx, bytecode.data(), bytecode.size(),
                                  JS_READ_OBJ_BYTECODE));
      if (JS_IsException(fn.val)) {
        throw std::runtime_error(detail::format_js_exception(ctx_.ctx));
      }
      detail::JsValueGuard shims_res(
          ctx_.ctx, JS_EvalFunction(ctx_.ctx, fn.release()));
      if (JS_IsException(shims_res.val)) {
        throw std::runtime_error(detail::format_js_exception(ctx_.ctx));
      }
      if (!config_.shims.custom_init_js.empty()) {
        (void)eval(config_.shims.custom_init_js, {}, "<shim_init>");
      }
    }

    qjs_debug::install_debug_runtime(ctx_.ctx, state_.debug_store);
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
    detail::JsValueGuard global(ctx_.ctx, JS_GetGlobalObject(ctx_.ctx));
    bind_eval_context(global.val, bindings);

    struct CurrentScriptGuard {
      JSContext *ctx = nullptr;
      JSValue doc_obj = JS_UNDEFINED;
      bool active = false;
      CurrentScriptGuard(JSContext *c, JSValueConst g, lxq::NativeNodePtr sc,
                         const std::function<JSValue(lxq::NativeNodePtr)> &wrap)
          : ctx(c) {
        if (sc == nullptr) return;
        doc_obj = JS_GetPropertyStr(ctx, g, "document");
        if (JS_IsObject(doc_obj)) {
          JS_SetPropertyStr(ctx, doc_obj, "__xsel_current_script", wrap(sc));
          active = true;
        }
      }
      ~CurrentScriptGuard() {
        if (active && JS_IsObject(doc_obj)) {
          JS_SetPropertyStr(ctx, doc_obj, "__xsel_current_script", JS_NULL);
        }
        JS_FreeValue(ctx, doc_obj);
      }
    } cs_guard(ctx_.ctx, global.val, bindings.current_script,
               [this](lxq::NativeNodePtr n) {
                 return qjs_dom::wrap_node(ctx_.ctx, n);
               });

    set_deadline();
    DeadlineReset reset{deadline_};

    const std::string fname(filename);
    const std::string code_str(code);
    detail::JsValueGuard res(
        ctx_.ctx,
        JS_Eval(ctx_.ctx, code_str.c_str(), code_str.size(), fname.c_str(),
                JS_EVAL_TYPE_GLOBAL));

    if (JS_IsException(res.val)) {
      std::string msg = detail::format_js_exception(ctx_.ctx);
      if (state_.debug_store.config().enabled ||
          state_.debug_store.config().trace_missing_access) {
        qjs_debug::record_eval_error(state_.debug_store, msg);
      }
      throw std::runtime_error(std::move(msg));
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
    for (int outer = 0; outer < 16; ++outer) {
      (void)eval("if (typeof globalThis.__xsel_flush_events === 'function') "
                 "globalThis.__xsel_flush_events();",
                 {}, "<flush_events>");
      set_deadline();
      DeadlineReset reset{deadline_};
      JSContext *job_ctx = nullptr;
      bool ran_job = false;
      for (int i = 0; i < 1024 && JS_IsJobPending(rt_.rt); ++i) {
        int rc = JS_ExecutePendingJob(rt_.rt, &job_ctx);
        if (rc < 0) {
          std::string msg =
              detail::format_js_exception(job_ctx ? job_ctx : ctx_.ctx);
          if (state_.debug_store.config().enabled ||
              state_.debug_store.config().trace_missing_access) {
            qjs_debug::record_eval_error(state_.debug_store, msg);
          }
          throw std::runtime_error(std::move(msg));
        }
        if (rc == 0) {
          break;
        }
        ran_job = true;
      }
      if (!ran_job) {
        break;
      }
    }
  }

  size_t dom_mutation_count() const noexcept override {
    return state_.mutation_count;
  }

  void apply_mock(const JsMockSpec &spec) override {
    set_deadline();
    DeadlineReset reset{deadline_};
    qjs_debug::apply_mock_spec(ctx_.ctx, state_.debug_store, spec);
  }

  void spy(std::string_view path) override {
    qjs_debug::install_spy(ctx_.ctx, state_.debug_store, path);
  }

  JsDebugReport debug_report() const override {
    return state_.debug_store.report();
  }

  void clear_debug_report() override { state_.debug_store.clear(); }

  JsShimState shim_state() const override {
    set_deadline();
    DeadlineReset reset{deadline_};
    return qjs_debug::collect_shim_state(ctx_.ctx);
  }

private:
  struct DeadlineReset {
    std::chrono::steady_clock::time_point &d;
    ~DeadlineReset() { d = std::chrono::steady_clock::time_point::max(); }
  };

  void set_deadline() const noexcept {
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
                        qjs_dom::wrap_node(ctx_.ctx, bindings.node));
    }
    if (bindings.values != nullptr) {
      JSValue arr = JS_NewArray(ctx_.ctx);
      if (JS_IsException(arr)) {
        throw std::runtime_error(detail::format_js_exception(ctx_.ctx));
      }
      for (size_t i = 0; i < bindings.values->size(); ++i) {
        const auto &s = (*bindings.values)[i];
        if (JS_DefinePropertyValueUint32(
                ctx_.ctx, arr, static_cast<uint32_t>(i),
                JS_NewStringLen(ctx_.ctx, s.data(), s.size()),
                JS_PROP_C_W_E) < 0) {
          JS_FreeValue(ctx_.ctx, arr);
          throw std::runtime_error(detail::format_js_exception(ctx_.ctx));
        }
      }
      JS_SetPropertyStr(ctx_.ctx, global, "values", arr);
    }
    if (bindings.dict != nullptr) {
      JSValue d = detail::json_to_js(ctx_.ctx, *bindings.dict);
      if (JS_IsException(d)) {
        throw std::runtime_error(detail::format_js_exception(ctx_.ctx));
      }
      JS_SetPropertyStr(ctx_.ctx, global, "dict", d);
    }
  }

  JsConfig config_;
  qjs_dom::SessionState state_;
  mutable std::chrono::steady_clock::time_point deadline_ =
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
