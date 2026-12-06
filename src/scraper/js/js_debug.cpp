#include "scraper/js/js_debug.hpp"
#ifndef XSEL_USE_QUICKJS
#include "scraper/js/js_session.hpp"
#include <stdexcept>
#endif
#include <algorithm>

namespace scraper::js {

namespace {

template <typename T, typename ConvertFn>
jsoncons::json to_json_array(const std::vector<T> &items, ConvertFn &&convert) {
  jsoncons::json arr = jsoncons::json::array();
  for (const auto &item : items) {
    arr.push_back(convert(item));
  }
  return arr;
}

} // namespace

bool JsDebugReport::empty() const noexcept {
  return calls.empty() && mutations.empty() && missing_accesses.empty() &&
         console_logs.empty() && mocked_paths.empty() && dropped_entries == 0;
}

jsoncons::json JsDebugReport::to_json() const {
  jsoncons::json out = jsoncons::json::object();

  out.insert_or_assign("calls", to_json_array(calls, [](const JsCallRecord &r) {
    jsoncons::json j = jsoncons::json::object();
    j.insert_or_assign("seq", r.seq);
    j.insert_or_assign("path", r.path);
    j.insert_or_assign("args", r.args);
    j.insert_or_assign("result", r.result);
    j.insert_or_assign("threw", r.threw);
    if (r.threw) {
      j.insert_or_assign("error", r.error);
    }
    return j;
  }));

  out.insert_or_assign(
      "mutations", to_json_array(mutations, [](const JsDomMutationRecord &r) {
        jsoncons::json j = jsoncons::json::object();
        j.insert_or_assign("seq", r.seq);
        j.insert_or_assign("op", r.op);
        j.insert_or_assign("target", r.target);
        if (!r.name.empty()) {
          j.insert_or_assign("name", r.name);
        }
        if (!r.old_value.empty()) {
          j.insert_or_assign("old_value", r.old_value);
        }
        if (!r.new_value.empty()) {
          j.insert_or_assign("new_value", r.new_value);
        }
        return j;
      }));

  out.insert_or_assign(
      "missing_accesses",
      to_json_array(missing_accesses, [](const JsMissingAccessRecord &r) {
        jsoncons::json j = jsoncons::json::object();
        j.insert_or_assign("seq", r.seq);
        j.insert_or_assign("target", r.target);
        j.insert_or_assign("property", r.property);
        j.insert_or_assign("kind", r.kind);
        if (r.kind == "call") {
          j.insert_or_assign("args", r.args);
        }
        return j;
      }));

  out.insert_or_assign(
      "console_logs",
      to_json_array(console_logs, [](const JsConsoleRecord &r) {
        jsoncons::json j = jsoncons::json::object();
        j.insert_or_assign("seq", r.seq);
        j.insert_or_assign("level", r.level);
        j.insert_or_assign("args", r.args);
        return j;
      }));

  jsoncons::json paths = jsoncons::json::array();
  for (const auto &p : mocked_paths) {
    paths.push_back(p);
  }
  out.insert_or_assign("mocked_paths", std::move(paths));
  out.insert_or_assign("dropped_entries", dropped_entries);
  return out;
}

void JsDebugStore::record_call(JsCallRecord rec) {
  append_bounded(report_.calls, std::move(rec),
                 [](JsTraceSink &s, const JsCallRecord &r) { s.on_call(r); });
}

void JsDebugStore::record_mutation(JsDomMutationRecord rec) {
  append_bounded(
      report_.mutations, std::move(rec),
      [](JsTraceSink &s, const JsDomMutationRecord &r) { s.on_mutation(r); });
}

void JsDebugStore::record_missing_access(JsMissingAccessRecord rec) {
  append_bounded(report_.missing_accesses, std::move(rec),
                 [](JsTraceSink &s, const JsMissingAccessRecord &r) {
                   s.on_missing_access(r);
                 });
}

void JsDebugStore::record_console(JsConsoleRecord rec) {
  append_bounded(
      report_.console_logs, std::move(rec),
      [](JsTraceSink &s, const JsConsoleRecord &r) { s.on_console(r); });
}

void JsDebugStore::add_mocked_path(std::string path) {
  if (std::find(report_.mocked_paths.begin(), report_.mocked_paths.end(),
                path) == report_.mocked_paths.end()) {
    report_.mocked_paths.push_back(std::move(path));
  }
}

void JsDebugStore::clear() {
  report_ = JsDebugReport{};
  seq_ = 0;
}

#ifndef XSEL_USE_QUICKJS
std::shared_ptr<JsSession> make_js_session(lxq::NativeDocPtr,
                                           const JsConfig &) {
  throw std::runtime_error(
      "QuickJS support is disabled in this build (XSEL_USE_QUICKJS=OFF)");
}
#endif

} // namespace scraper::js
