#include "scraper/js/js_debug.hpp"
#include "scraper/js/js_session.hpp"
#ifndef XSEL_USE_QUICKJS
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

jsoncons::json string_map_to_json(const std::map<std::string, std::string> &m) {
  jsoncons::json obj = jsoncons::json::object();
  for (const auto &[k, v] : m) {
    obj.insert_or_assign(k, v);
  }
  return obj;
}

std::string build_dotted_path(std::string_view target,
                              std::string_view property) {
  if (target.empty()) {
    return std::string(property);
  }
  if (property.empty()) {
    return std::string(target);
  }
  std::string out(target);
  out.push_back('.');
  out.append(property);
  return out;
}

std::string quote_str(std::string_view s) {
  std::string out = "\"";
  for (unsigned char c : s) {
    switch (c) {
    case '\\':
      out.append("\\\\");
      break;
    case '"':
      out.append("\\\"");
      break;
    case '\n':
      out.append("\\n");
      break;
    case '\r':
      out.append("\\r");
      break;
    case '\t':
      out.append("\\t");
      break;
    default:
      if (c < 0x20) {
        char buf[7];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
        out.append(buf);
      } else {
        out.push_back(static_cast<char>(c));
      }
      break;
    }
  }
  out.push_back('"');
  return out;
}

struct MockSuggestionRule {
  std::string_view kind;
  void (*apply)(JsNeededMockRecord &rec);
};

void suggest_value(JsNeededMockRecord &rec) {
  std::string qpath = quote_str(rec.path);
  rec.suggested_dsl = "js_mock(" + qpath + ", \"<value>\")";
  rec.suggested_python = "s.js_mock_value(" + qpath + ", \"<value>\")";
  rec.suggested_cli = "--js-mock " + rec.path + "='\"<value>\"'";
}

void suggest_fn(JsNeededMockRecord &rec) {
  std::string qpath = quote_str(rec.path);
  rec.suggested_dsl = "js_mock_fn(" + qpath + ", \"() => null\")";
  rec.suggested_python = "s.js_mock_fn(" + qpath + ", \"() => null\")";
  rec.suggested_cli =
      "--js-shim-config '{\"custom_init_js\": \"" + rec.path + " = () => null;\"}'";
}

void suggest_fetch(JsNeededMockRecord &rec) {
  std::string qurl = quote_str(rec.path);
  rec.suggested_dsl = "js_mock_fetch(" + qurl + ", 200, \"{}\")";
  rec.suggested_python = "s.js_mock_fetch(" + qurl + ", 200, \"{}\")";
  rec.suggested_cli =
      "--js-mock-fetch " + rec.path + " (or use DSL js_mock_fetch)";
}

void suggest_storage(JsNeededMockRecord &rec) {
  std::string cfg_key = rec.target == "sessionStorage"
                            ? "initial_session_storage"
                            : "initial_local_storage";
  std::string qkey = quote_str(rec.key);
  rec.suggested_dsl =
      "eval_js(\"" + rec.target + ".setItem(" + qkey + ", '<value>')\")";
  rec.suggested_python = "s.set_js_shim_config({\"" + cfg_key + "\": {" +
                         qkey + ": \"<value>\"}})";
  rec.suggested_cli = "--js-shim-config '{\"" + cfg_key + "\": {" + qkey +
                      ": \"<value>\"}}'";
}

void suggest_cookie(JsNeededMockRecord &rec) {
  rec.suggested_dsl = "eval_js(\"document.cookie = 'name=value'\")";
  rec.suggested_python =
      "s.set_js_shim_config({\"initial_cookies\": [\"name=value\"]})";
  rec.suggested_cli =
      "--js-shim-config '{\"initial_cookies\": [\"name=value\"]}'";
}

void suggest_match_media(JsNeededMockRecord &rec) {
  std::string qquery = quote_str(rec.key);
  rec.suggested_dsl =
      "/* matchMedia(" + qquery + ") — configure via custom_init_js or C++ mock_match_media */";
  rec.suggested_python =
      "s.set_js_shim_config({\"custom_init_js\": \"__xsel_add_media_mock(" +
      qquery + ", true);\"})";
  rec.suggested_cli =
      "--js-shim-config '{\"custom_init_js\": \"__xsel_add_media_mock(" +
      qquery + ", true);\"}'";
}

void populate_mock_suggestions(JsNeededMockRecord &rec) {
  static constexpr MockSuggestionRule kRules[] = {
      {"value", &suggest_value},
      {"global_error", &suggest_value},
      {"fn", &suggest_fn},
      {"fetch", &suggest_fetch},
      {"storage", &suggest_storage},
      {"cookie", &suggest_cookie},
      {"match_media", &suggest_match_media},
  };
  for (const auto &rule : kRules) {
    if (rec.kind == rule.kind) {
      rule.apply(rec);
      return;
    }
  }
  suggest_value(rec);
}

} // namespace

bool JsDebugReport::empty() const noexcept {
  return calls.empty() && mutations.empty() && missing_accesses.empty() &&
         console_logs.empty() && needed_mocks.empty() && mocked_paths.empty() &&
         dropped_entries == 0;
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

  out.insert_or_assign(
      "needed_mocks",
      to_json_array(needed_mocks, [](const JsNeededMockRecord &r) {
        jsoncons::json j = jsoncons::json::object();
        j.insert_or_assign("kind", r.kind);
        j.insert_or_assign("target", r.target);
        j.insert_or_assign("key", r.key);
        j.insert_or_assign("path", r.path);
        j.insert_or_assign("count", r.count);
        if (!r.sample_args.empty()) {
          j.insert_or_assign("sample_args", r.sample_args);
        }
        j.insert_or_assign("suggested_dsl", r.suggested_dsl);
        j.insert_or_assign("suggested_python", r.suggested_python);
        j.insert_or_assign("suggested_cli", r.suggested_cli);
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
  JsNeededMockRecord needed;
  needed.kind = rec.kind == "call" ? "fn" : "value";
  needed.target = rec.target;
  needed.key = rec.property;
  needed.path = build_dotted_path(rec.target, rec.property);
  if (rec.kind == "call") {
    needed.sample_args = rec.args;
  }
  record_needed_mock(std::move(needed));

  append_bounded(report_.missing_accesses, std::move(rec),
                 [](JsTraceSink &s, const JsMissingAccessRecord &r) {
                   s.on_missing_access(r);
                 });
}

void JsDebugStore::record_needed_mock(JsNeededMockRecord rec) {
  if (rec.path.empty()) {
    rec.path = build_dotted_path(rec.target, rec.key);
  }
  for (auto &existing : report_.needed_mocks) {
    if (existing.kind == rec.kind && existing.path == rec.path &&
        existing.key == rec.key) {
      ++existing.count;
      if (existing.sample_args.empty() && !rec.sample_args.empty()) {
        existing.sample_args = std::move(rec.sample_args);
      }
      return;
    }
  }
  if (config_.max_trace_entries > 0 &&
      report_.needed_mocks.size() >= config_.max_trace_entries) {
    return;
  }
  populate_mock_suggestions(rec);
  report_.needed_mocks.push_back(std::move(rec));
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

bool JsShimState::empty() const noexcept {
  return local_storage.empty() && session_storage.empty() && cookies.empty() &&
         location_href.empty() && history_length <= 1 &&
         history_state.is_null() && fetch_requests.empty() && beacons.empty() &&
         performance_entries.empty() && window_globals.empty() && extra.empty();
}

jsoncons::json JsShimState::to_json() const {
  jsoncons::json out = jsoncons::json::object();
  out.insert_or_assign("local_storage", string_map_to_json(local_storage));
  out.insert_or_assign("session_storage", string_map_to_json(session_storage));
  out.insert_or_assign("cookies", string_map_to_json(cookies));
  out.insert_or_assign("location_href", location_href);
  out.insert_or_assign("history_length", history_length);
  out.insert_or_assign("history_state", history_state);
  out.insert_or_assign(
      "fetch_requests",
      to_json_array(fetch_requests, [](const JsFetchRequestRecord &r) {
        jsoncons::json j = jsoncons::json::object();
        j.insert_or_assign("url", r.url);
        j.insert_or_assign("method", r.method);
        j.insert_or_assign("headers", r.headers);
        j.insert_or_assign("body", r.body);
        j.insert_or_assign("matched", r.matched);
        return j;
      }));
  out.insert_or_assign(
      "beacons", to_json_array(beacons, [](const JsBeaconRecord &r) {
        jsoncons::json j = jsoncons::json::object();
        j.insert_or_assign("url", r.url);
        j.insert_or_assign("data", r.data);
        return j;
      }));
  out.insert_or_assign("performance_entries", performance_entries);
  out.insert_or_assign("window_globals", window_globals);
  jsoncons::json extra_obj = jsoncons::json::object();
  for (const auto &[k, v] : extra) {
    extra_obj.insert_or_assign(k, v);
  }
  out.insert_or_assign("extra", std::move(extra_obj));
  return out;
}

jsoncons::json shim_config_to_json(const JsShimConfig &cfg) {
  jsoncons::json out = jsoncons::json::object();
  out["enable_storage"] = cfg.enable_storage;
  out["enable_fetch_stub"] = cfg.enable_fetch_stub;
  out["enable_observers"] = cfg.enable_observers;
  out["enable_timers"] = cfg.enable_timers;
  out["enable_dom_polyfills"] = cfg.enable_dom_polyfills;
  out["enable_crypto"] = cfg.enable_crypto;
  out["enable_encoding"] = cfg.enable_encoding;
  out["user_agent"] = cfg.user_agent;
  out["platform"] = cfg.platform;
  out["language"] = cfg.language;
  out["languages"] = to_json_array(cfg.languages,
                                   [](const std::string &s) { return jsoncons::json(s); });
  out["screen_width"] = cfg.screen_width;
  out["screen_height"] = cfg.screen_height;
  out["inner_width"] = cfg.inner_width;
  out["inner_height"] = cfg.inner_height;
  out["device_pixel_ratio"] = cfg.device_pixel_ratio;
  out["referrer"] = cfg.referrer;
  out["initial_cookies"] = to_json_array(
      cfg.initial_cookies, [](const std::string &s) { return jsoncons::json(s); });

  auto map_to_obj = [](const std::map<std::string, std::string> &m) {
    jsoncons::json obj = jsoncons::json::object();
    for (const auto &[k, v] : m) {
      obj[k] = v;
    }
    return obj;
  };
  out["initial_local_storage"] = map_to_obj(cfg.initial_local_storage);
  out["initial_session_storage"] = map_to_obj(cfg.initial_session_storage);
  out["max_interval_ticks"] = cfg.max_interval_ticks;
  return out;
}

JsShimConfig json_to_shim_config(const jsoncons::json &j) {
  JsShimConfig cfg;
  if (!j.is_object()) {
    return cfg;
  }
  auto read_bool = [&](const char *k, bool &dst) {
    if (j.contains(k) && j[k].is_bool()) dst = j[k].as<bool>();
  };
  auto read_str = [&](const char *k, std::string &dst) {
    if (j.contains(k) && j[k].is_string()) dst = j[k].as<std::string>();
  };
  auto read_int = [&](const char *k, int &dst) {
    if (j.contains(k) && j[k].is_number()) dst = j[k].as<int>();
  };
  auto read_vec = [&](const char *k, std::vector<std::string> &dst) {
    if (j.contains(k) && j[k].is_array()) {
      dst.clear();
      for (const auto &item : j[k].array_range()) {
        if (item.is_string()) dst.push_back(item.as<std::string>());
      }
    }
  };
  auto read_map = [&](const char *k, std::map<std::string, std::string> &dst) {
    if (j.contains(k) && j[k].is_object()) {
      dst.clear();
      for (const auto &kv : j[k].object_range()) {
        dst[std::string(kv.key())] =
            kv.value().is_string() ? kv.value().as<std::string>()
                                   : kv.value().to_string();
      }
    }
  };

  read_bool("enable_storage", cfg.enable_storage);
  read_bool("enable_fetch_stub", cfg.enable_fetch_stub);
  read_bool("enable_observers", cfg.enable_observers);
  read_bool("enable_timers", cfg.enable_timers);
  read_bool("enable_dom_polyfills", cfg.enable_dom_polyfills);
  read_bool("enable_crypto", cfg.enable_crypto);
  read_bool("enable_encoding", cfg.enable_encoding);
  read_str("user_agent", cfg.user_agent);
  read_str("platform", cfg.platform);
  read_str("language", cfg.language);
  read_vec("languages", cfg.languages);
  read_int("screen_width", cfg.screen_width);
  read_int("screen_height", cfg.screen_height);
  read_int("inner_width", cfg.inner_width);
  read_int("inner_height", cfg.inner_height);
  if (j.contains("device_pixel_ratio") && j["device_pixel_ratio"].is_number()) {
    cfg.device_pixel_ratio = j["device_pixel_ratio"].as<double>();
  }
  read_str("referrer", cfg.referrer);
  read_vec("initial_cookies", cfg.initial_cookies);
  read_map("initial_local_storage", cfg.initial_local_storage);
  read_map("initial_session_storage", cfg.initial_session_storage);
  read_int("max_interval_ticks", cfg.max_interval_ticks);
  read_str("custom_init_js", cfg.custom_init_js);
  return cfg;
}

#if !defined(XSEL_USE_QUICKJS) && !defined(XSEL_USE_BROWSER_DOM)
std::shared_ptr<JsSession> make_js_session(lxq::NativeDocPtr,
                                           const JsConfig &) {
  throw std::runtime_error(
      "QuickJS support is disabled in this build (XSEL_USE_QUICKJS=OFF)");
}
#endif

} // namespace scraper::js
