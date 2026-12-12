#include <lxml2-query.h>
#include "scraper/js/js_session.hpp"
#include <emscripten.h>
#include <emscripten/val.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace scraper::js {

namespace {

// clang-format off
EM_JS(char *, js_eval_with_bindings,
      (emscripten::EM_VAL doc_handle, emscripten::EM_VAL node_handle,
       emscripten::EM_VAL script_handle,
       const char *code_ptr, int code_len,
       const char *values_json_ptr, int values_json_len,
       const char *dict_json_ptr, int dict_json_len,
       int *out_has_value, int *out_is_error), {
  const code = UTF8ToString(code_ptr, code_len);
  const values = JSON.parse(UTF8ToString(values_json_ptr, values_json_len));
  const dict = JSON.parse(UTF8ToString(dict_json_ptr, dict_json_len));
  const rawDoc = Emval.toValue(doc_handle);
  const doc = (rawDoc !== null && rawDoc !== undefined)
      ? rawDoc
      : (typeof document !== 'undefined' ? document : null);
  const node = Emval.toValue(node_handle) ?? null;
  const currentScript = Emval.toValue(script_handle) ?? null;

  try {
    let result;
    if (code.startsWith('@cb:')) {
      const cbName = code.slice(4).trim();
      const cbs = globalThis.__xsel2Callbacks;
      const cb = cbs && typeof cbs === 'object' ? cbs[cbName] : undefined;
      if (typeof cb !== 'function') {
        throw new Error(
          `Registered xsel2 JS callback not found: "${cbName}". Call xsel.registerCallback("${cbName}", fn) first.`
        );
      }
      result = cb(node, doc, values, dict, currentScript);
    } else {
      const fn = new Function('node', 'document', 'values', 'dict', 'currentScript', code);
      result = fn(node, doc, values, dict, currentScript);
    }
    setValue(out_is_error, 0, 'i32');
    if (result === undefined) {
      setValue(out_has_value, 0, 'i32');
      return 0;
    }
    setValue(out_has_value, 1, 'i32');
    const serialized = JSON.stringify(result === null ? null : result);
    return stringToNewUTF8(serialized === undefined ? 'null' : serialized);
  } catch (e) {
    setValue(out_is_error, 1, 'i32');
    setValue(out_has_value, 0, 'i32');
    const rawMsg = (e && e.stack) ? String(e.stack) : String(e);
    const isCsp = (e && e.name === 'EvalError') ||
      /unsafe-eval|Content Security Policy|CSP/i.test(rawMsg);
    const msg = isCsp
      ? (rawMsg + '\n[xsel2] Hint: eval_js / new Function is blocked by Content Security Policy. Register a callback with xsel.registerCallback("name", fn) and invoke it via "@cb:name".')
      : rawMsg;
    return stringToNewUTF8(msg);
  }
});

EM_JS(void, js_set_dotted_path, (const char *path_ptr, int path_len, const char *val_json_ptr, int val_json_len), {
  const path = UTF8ToString(path_ptr, path_len).split('.');
  const val = JSON.parse(UTF8ToString(val_json_ptr, val_json_len));
  let cur = globalThis;
  for (let i = 0; i + 1 < path.length; ++i) {
    const k = path[i];
    if (cur[k] === undefined || cur[k] === null || typeof cur[k] !== 'object') {
      cur[k] = {};
    }
    cur = cur[k];
  }
  if (path.length > 0) {
    cur[path[path.length - 1]] = val;
  }
});

EM_JS(void, js_set_dotted_fn, (const char *path_ptr, int path_len, const char *fn_code_ptr, int fn_code_len), {
  const path = UTF8ToString(path_ptr, path_len).split('.');
  const fnCode = UTF8ToString(fn_code_ptr, fn_code_len);
  const fn = new Function('return (' + fnCode + ')')();
  let cur = globalThis;
  for (let i = 0; i + 1 < path.length; ++i) {
    const k = path[i];
    if (cur[k] === undefined || cur[k] === null || typeof cur[k] !== 'object') {
      cur[k] = {};
    }
    cur = cur[k];
  }
  if (path.length > 0) {
    cur[path[path.length - 1]] = fn;
  }
});
// clang-format on

class BrowserJsSession final : public JsSession {
public:
  BrowserJsSession(lxq::NativeDocPtr doc, const JsConfig &config)
      : doc_(doc), config_(config) {
    if (!config_.shims.custom_init_js.empty()) {
      (void)eval(config_.shims.custom_init_js, {}, "<custom_init_js>");
    }
  }

  JsEvalResult eval(std::string_view code, const JsEvalBindings &bindings,
                    std::string_view filename) override {
    (void)filename;
    emscripten::val js_doc =
        doc_ != nullptr ? lxq::browser::getDocVal(doc_) : emscripten::val::null();
    emscripten::val js_node = bindings.node != nullptr
                                  ? lxq::browser::getNodeVal(bindings.node)
                                  : emscripten::val::null();
    emscripten::val js_script =
        bindings.current_script != nullptr
            ? lxq::browser::getNodeVal(bindings.current_script)
            : emscripten::val::null();

    jsoncons::json vals_json = jsoncons::json::array();
    if (bindings.values != nullptr) {
      for (const auto &v : *bindings.values) {
        vals_json.push_back(v);
      }
    }
    std::string vals_str;
    vals_json.dump(vals_str);

    std::string dict_str = "{}";
    if (bindings.dict != nullptr) {
      dict_str.clear();
      bindings.dict->dump(dict_str);
    }

    int has_value = 0;
    int is_error = 0;
    char *raw = js_eval_with_bindings(
        js_doc.as_handle(), js_node.as_handle(), js_script.as_handle(),
        code.data(), static_cast<int>(code.size()),
        vals_str.data(), static_cast<int>(vals_str.size()), dict_str.data(),
        static_cast<int>(dict_str.size()), &has_value, &is_error);

    std::string payload;
    if (raw != nullptr) {
      payload.assign(raw);
      std::free(raw);
    }

    if (is_error != 0) {
      throw std::runtime_error("BrowserJS error: " + payload);
    }

    JsEvalResult out;
    out.has_value = (has_value != 0);
    if (out.has_value && !payload.empty()) {
      out.value = jsoncons::json::parse(payload);
    }
    return out;
  }

  void flush_events() override {}

  size_t dom_mutation_count() const noexcept override {
    return mutation_count_;
  }

  void apply_mock(const JsMockSpec &spec) override {
    if (const auto *v = std::get_if<MockValueSpec>(&spec)) {
      std::string dumped;
      v->value.dump(dumped);
      js_set_dotted_path(v->path.data(), static_cast<int>(v->path.size()),
                         dumped.data(), static_cast<int>(dumped.size()));
    } else if (const auto *f = std::get_if<MockFnSpec>(&spec)) {
      js_set_dotted_fn(f->path.data(), static_cast<int>(f->path.size()),
                       f->js_code.data(), static_cast<int>(f->js_code.size()));
    } else if (const auto *fr = std::get_if<MockFnReturnSpec>(&spec)) {
      std::string dumped;
      fr->value.dump(dumped);
      const std::string fn_code = "() => (" + dumped + ")";
      js_set_dotted_fn(fr->path.data(), static_cast<int>(fr->path.size()),
                       fn_code.data(), static_cast<int>(fn_code.size()));
    }
  }

  void spy(std::string_view path) override {
    spied_paths_.emplace_back(path);
    const std::string p(path);
    const std::string code =
        "(function(){ const parts = " +
        jsoncons::json(p).to_string() +
        ".split('.'); let cur = globalThis; for(let i=0;i+1<parts.length;++i){cur=cur?.[parts[i]];} "
        "const k = parts[parts.length-1]; const orig = cur && cur[k]; "
        "if (typeof orig === 'function') { cur[k] = function(...args){ return orig.apply(this, args); }; } })();";
    (void)eval(code, {}, "<spy>");
  }

  JsDebugReport debug_report() const override { return report_; }
  void clear_debug_report() override { report_ = JsDebugReport{}; }
  JsShimState shim_state() const override { return JsShimState{}; }

private:
  lxq::NativeDocPtr doc_ = nullptr;
  JsConfig config_;
  size_t mutation_count_ = 0;
  std::vector<std::string> spied_paths_;
  JsDebugReport report_;
};

} // namespace

std::shared_ptr<JsSession> make_js_session(lxq::NativeDocPtr doc,
                                           const JsConfig &config) {
  return std::make_shared<BrowserJsSession>(doc, config);
}

} // namespace scraper::js
