#pragma once

#include <jsoncons/json.hpp>
#include <quickjs.h>
#include <stdexcept>
#include <string>
#include <string_view>

namespace scraper::js::detail {

/// RAII wrapper for `JSRuntime*`.
struct JsRuntimeGuard {
  JSRuntime *rt = nullptr;
  JsRuntimeGuard() : rt(JS_NewRuntime()) {
    if (!rt) {
      throw std::runtime_error("Failed to create QuickJS runtime");
    }
  }
  ~JsRuntimeGuard() {
    if (rt) {
      JS_FreeRuntime(rt);
    }
  }
  JsRuntimeGuard(const JsRuntimeGuard &) = delete;
  JsRuntimeGuard &operator=(const JsRuntimeGuard &) = delete;
};

/// RAII wrapper for `JSContext*`.
struct JsContextGuard {
  JSContext *ctx = nullptr;
  explicit JsContextGuard(JSRuntime *rt) : ctx(JS_NewContext(rt)) {
    if (!ctx) {
      throw std::runtime_error("Failed to create QuickJS context");
    }
  }
  ~JsContextGuard() {
    if (ctx) {
      JS_FreeContext(ctx);
    }
  }
  JsContextGuard(const JsContextGuard &) = delete;
  JsContextGuard &operator=(const JsContextGuard &) = delete;
};

/// RAII wrapper for an owned `JSValue`.
struct JsValueGuard {
  JSContext *ctx = nullptr;
  JSValue val = JS_UNDEFINED;

  JsValueGuard() = default;
  JsValueGuard(JSContext *c, JSValue v) noexcept : ctx(c), val(v) {}
  ~JsValueGuard() { reset(); }

  JsValueGuard(const JsValueGuard &) = delete;
  JsValueGuard &operator=(const JsValueGuard &) = delete;
  JsValueGuard(JsValueGuard &&other) noexcept : ctx(other.ctx), val(other.val) {
    other.val = JS_UNDEFINED;
  }
  JsValueGuard &operator=(JsValueGuard &&other) noexcept {
    if (this != &other) {
      reset();
      ctx = other.ctx;
      val = other.val;
      other.val = JS_UNDEFINED;
    }
    return *this;
  }

  void reset() noexcept {
    if (ctx && !JS_IsUndefined(val)) {
      JS_FreeValue(ctx, val);
    }
    val = JS_UNDEFINED;
  }

  [[nodiscard]] JSValue release() noexcept {
    JSValue out = val;
    val = JS_UNDEFINED;
    return out;
  }
};

/// RAII wrapper for `JS_ToCString` / `JS_FreeCString`.
struct JsStr {
  JSContext *ctx = nullptr;
  size_t len = 0;
  const char *ptr = nullptr;

  JsStr(JSContext *c, JSValueConst v) noexcept
      : ctx(c), ptr(JS_ToCStringLen(c, &len, v)) {}
  ~JsStr() {
    if (ctx && ptr) {
      JS_FreeCString(ctx, ptr);
    }
  }
  JsStr(const JsStr &) = delete;
  JsStr &operator=(const JsStr &) = delete;

  [[nodiscard]] explicit operator bool() const noexcept {
    return ptr != nullptr;
  }
  [[nodiscard]] std::string_view view() const noexcept {
    return ptr ? std::string_view(ptr, len) : std::string_view{};
  }
  [[nodiscard]] std::string str() const {
    return ptr ? std::string(ptr, len) : std::string{};
  }
};

/// Extracts and formats the pending QuickJS exception (including stack if present).
[[nodiscard]] inline std::string format_js_exception(JSContext *ctx) {
  JsValueGuard ex(ctx, JS_GetException(ctx));
  JsStr msg(ctx, ex.val);
  std::string out = msg ? msg.str() : "Unknown JS error";
  if (JS_IsObject(ex.val)) {
    JsValueGuard stack(ctx, JS_GetPropertyStr(ctx, ex.val, "stack"));
    if (JS_IsException(stack.val)) {
      JS_FreeValue(ctx, JS_GetException(ctx));
    } else if (!JS_IsUndefined(stack.val)) {
      JsStr stack_str(ctx, stack.val);
      if (stack_str && !stack_str.view().empty()) {
        out.push_back('\n');
        out.append(stack_str.view());
      }
    }
  }
  return out;
}

/// Converts a `jsoncons::json` value into a QuickJS `JSValue`.
[[nodiscard]] inline JSValue json_to_js(JSContext *ctx,
                                        const jsoncons::json &j,
                                        int depth = 0) {
  constexpr int kMaxDepth = 64;
  if (depth > kMaxDepth) {
    return JS_ThrowRangeError(ctx,
                              "JSON to JS conversion exceeded max depth (64)");
  }
  if (j.is_null()) {
    return JS_NULL;
  }
  if (j.is_bool()) {
    return JS_NewBool(ctx, j.as_bool() ? 1 : 0);
  }
  if (j.is_int64()) {
    return JS_NewInt64(ctx, j.as<int64_t>());
  }
  if (j.is_uint64()) {
    const uint64_t u = j.as<uint64_t>();
    if (u <= static_cast<uint64_t>(INT64_MAX)) {
      return JS_NewInt64(ctx, static_cast<int64_t>(u));
    }
    return JS_NewFloat64(ctx, static_cast<double>(u));
  }
  if (j.is_double()) {
    return JS_NewFloat64(ctx, j.as_double());
  }
  if (j.is_string()) {
    const auto sv = j.as_string_view();
    return JS_NewStringLen(ctx, sv.data(), sv.size());
  }
  if (j.is_array()) {
    JsValueGuard arr(ctx, JS_NewArray(ctx));
    if (JS_IsException(arr.val)) {
      return JS_EXCEPTION;
    }
    uint32_t idx = 0;
    for (const auto &el : j.array_range()) {
      JSValue child = json_to_js(ctx, el, depth + 1);
      if (JS_IsException(child)) {
        return JS_EXCEPTION;
      }
      if (JS_DefinePropertyValueUint32(ctx, arr.val, idx++, child,
                                       JS_PROP_C_W_E) < 0) {
        return JS_EXCEPTION;
      }
    }
    return arr.release();
  }
  if (j.is_object()) {
    JsValueGuard obj(ctx, JS_NewObject(ctx));
    if (JS_IsException(obj.val)) {
      return JS_EXCEPTION;
    }
    for (const auto &kv : j.object_range()) {
      JSValue val = json_to_js(ctx, kv.value(), depth + 1);
      if (JS_IsException(val)) {
        return JS_EXCEPTION;
      }
      const std::string key(kv.key());
      if (JS_SetPropertyStr(ctx, obj.val, key.c_str(), val) < 0) {
        return JS_EXCEPTION;
      }
    }
    return obj.release();
  }
  return JS_UNDEFINED;
}

/// Converts a QuickJS `JSValueConst` into a `jsoncons::json` value.
[[nodiscard]] inline jsoncons::json js_to_json(JSContext *ctx, JSValueConst val,
                                               int depth = 0) {
  constexpr int kMaxDepth = 64;
  if (depth > kMaxDepth) {
    throw std::runtime_error("JS to JSON conversion exceeded max depth (64)");
  }
  if (JS_IsNull(val) || JS_IsUndefined(val)) {
    return jsoncons::json::null();
  }
  if (JS_IsBool(val)) {
    return jsoncons::json(JS_ToBool(ctx, val) != 0);
  }
  if (JS_IsNumber(val)) {
    if (JS_VALUE_GET_TAG(val) == JS_TAG_INT) {
      int32_t i = 0;
      JS_ToInt32(ctx, &i, val);
      return jsoncons::json(static_cast<int64_t>(i));
    }
    double d = 0.0;
    JS_ToFloat64(ctx, &d, val);
    // Preserve exact int64 when float64 represents an integer in safe range
    if (d >= -9007199254740991.0 && d <= 9007199254740991.0 &&
        static_cast<double>(static_cast<int64_t>(d)) == d) {
      return jsoncons::json(static_cast<int64_t>(d));
    }
    return jsoncons::json(d);
  }
  if (JS_IsString(val)) {
    JsStr s(ctx, val);
    if (!s) {
      throw std::runtime_error("Failed to convert JS string");
    }
    return jsoncons::json(s.view());
  }
  if (JS_IsArray(val)) {
    constexpr int64_t kMaxArrayLength = 1'000'000;
    JsValueGuard len_val(ctx, JS_GetPropertyStr(ctx, val, "length"));
    if (JS_IsException(len_val.val)) {
      throw std::runtime_error(format_js_exception(ctx));
    }
    int64_t len = 0;
    if (JS_ToInt64(ctx, &len, len_val.val) < 0 || len < 0) {
      throw std::runtime_error("Invalid JS array length");
    }
    if (len > kMaxArrayLength) {
      throw std::runtime_error(
          "JS array length exceeds maximum allowed size (1000000)");
    }
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(static_cast<size_t>(len));
    for (int64_t i = 0; i < len; ++i) {
      JsValueGuard el(ctx,
                      JS_GetPropertyUint32(ctx, val, static_cast<uint32_t>(i)));
      if (JS_IsException(el.val)) {
        throw std::runtime_error(format_js_exception(ctx));
      }
      arr.push_back(js_to_json(ctx, el.val, depth + 1));
    }
    return arr;
  }
  if (JS_IsObject(val)) {
    jsoncons::json obj = jsoncons::json::object();
    struct PropEnumGuard {
      JSContext *c = nullptr;
      JSPropertyEnum *props = nullptr;
      uint32_t count = 0;
      ~PropEnumGuard() {
        if (props != nullptr) {
          JS_FreePropertyEnum(c, props, count);
        }
      }
    } peg{ctx};
    if (JS_GetOwnPropertyNames(ctx, &peg.props, &peg.count, val,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
      throw std::runtime_error(format_js_exception(ctx));
    }
    for (uint32_t i = 0; i < peg.count; ++i) {
      JsValueGuard key_val(ctx, JS_AtomToString(ctx, peg.props[i].atom));
      if (JS_IsException(key_val.val)) {
        throw std::runtime_error(format_js_exception(ctx));
      }
      JsStr key_s(ctx, key_val.val);
      if (!key_s) {
        continue;
      }
      JsValueGuard prop_val(ctx, JS_GetProperty(ctx, val, peg.props[i].atom));
      if (JS_IsException(prop_val.val)) {
        throw std::runtime_error(format_js_exception(ctx));
      }
      if (!JS_IsUndefined(prop_val.val) && !JS_IsFunction(ctx, prop_val.val)) {
        obj.insert_or_assign(key_s.view(),
                             js_to_json(ctx, prop_val.val, depth + 1));
      }
    }
    return obj;
  }
  JsStr fallback(ctx, val);
  if (!fallback) {
    throw std::runtime_error("Failed to convert JS value to string");
  }
  return jsoncons::json(fallback.view());
}

} // namespace scraper::js::detail
