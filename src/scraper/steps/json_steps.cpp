#include "scraper/steps/json_steps.hpp"
#include "common/json_utils.hpp"
#include "common/string_utils.hpp"
#include "scraper/steps/block_steps.hpp"
#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <absl/strings/ascii.h>
#include <absl/strings/numbers.h>
#include <absl/strings/str_format.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace scraper {

namespace {

std::string join_values(const std::vector<std::string> &values) {
  std::string combined;
  for (size_t i = 0; i < values.size(); ++i) {
    if (i > 0) {
      combined.push_back('\n');
    }
    combined += values[i];
  }
  return combined;
}

template <typename ParseFn>
void parse_and_store(std::vector<std::string> &values, jsoncons::json &dict,
                     const std::string &objname, bool strict,
                     const InsertOptions &insert_opts, ExecutionContext &ctx,
                     size_t ExtractionMetrics::*failure_counter,
                     bool track_bytes, ParseFn &&parse_fn) {
  if (values.empty()) {
    return;
  }
  const std::string combined = join_values(values);
  values.clear();
  if (track_bytes && ctx.metrics != nullptr) {
    ctx.metrics->bytes_scanned += combined.size();
  }
  try {
    jsoncons::json parsed = parse_fn(combined);
    if (xsel::common::is_empty_json(parsed) && !insert_opts.allow_empty) {
      return;
    }
    if (objname.empty()) {
      merge_into(dict, std::move(parsed), insert_opts.mode);
    } else {
      insert_into_json(dict, objname, std::move(parsed), insert_opts);
    }
  } catch (const std::exception &) {
    if (ctx.metrics != nullptr && failure_counter != nullptr) {
      ++(ctx.metrics->*failure_counter);
    }
    if (strict || ctx.strict_js) {
      throw;
    }
  }
}

const jsoncons::json &select_source_json(const jsoncons::json &dict,
                                         const std::string &source_key,
                                         ExecutionContext &ctx) {
  if (source_key.empty()) {
    return dict;
  }
  if (!dict.is_object() || !dict.contains(source_key)) {
    ctx.inc(&ExtractionMetrics::dict_key_misses);
    static const jsoncons::json kNull = jsoncons::json::null();
    return kNull;
  }
  return dict[source_key];
}

template <typename DumpFn>
void dump_from_dict(std::vector<std::string> &values, const jsoncons::json &dict,
                    const std::string &source_key, ExecutionContext &ctx,
                    DumpFn &&dump_fn) {
  const auto &src = select_source_json(dict, source_key, ctx);
  values.clear();
  values.push_back(dump_fn(src));
}

} // namespace

void JsonParseStep::apply(Node node, std::vector<std::string> &values,
                          jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void JsonParseStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &dict, ExecutionContext &ctx) {
  const bool is_strict = strict_ || ctx.strict_js;
  parse_and_store(
      values, dict, objname_, is_strict, insert_opts_, ctx,
      &ExtractionMetrics::json_parse_failures, !lenient_,
      [this, &ctx, is_strict](std::string_view input) {
        if (lenient_) {
          return detail::parse_js_with_metrics(
              input, /*simplify=*/true, is_strict, insert_opts_.allow_empty, ctx);
        }
        return xsel::query::parse_json(input, opts_);
      });
}

void JsonDumpStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void JsonDumpStep::apply(Node, std::vector<std::string> &values,
                         jsoncons::json &dict, ExecutionContext &ctx) {
  dump_from_dict(values, dict, source_key_, ctx,
                 [this](const jsoncons::json &src) {
                   return xsel::query::dump_json(src, pretty_, indent_);
                 });
}

void CsvParseStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void CsvParseStep::apply(Node, std::vector<std::string> &values,
                         jsoncons::json &dict, ExecutionContext &ctx) {
  parse_and_store(values, dict, objname_, strict_, insert_opts_, ctx,
                  &ExtractionMetrics::csv_parse_failures, true,
                  [this](std::string_view input) {
                    return xsel::query::decode_csv(input, opts_);
                  });
}

void CsvDumpStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void CsvDumpStep::apply(Node, std::vector<std::string> &values,
                        jsoncons::json &dict, ExecutionContext &ctx) {
  dump_from_dict(values, dict, source_key_, ctx,
                 [this](const jsoncons::json &src) {
                   return xsel::query::encode_csv(src, opts_);
                 });
}

jsoncons::json JsonSchemaStep::transform(const jsoncons::json &input) const {
  std::vector<std::string> errors;
  if (xsel::query::validate_json_schema(input, schema_, &errors)) {
    return input;
  }
  if (strict_) {
    std::string msg = "JSON Schema validation failed:";
    for (const auto &err : errors) {
      msg += "\n  - " + err;
    }
    throw std::runtime_error(msg);
  }
  jsoncons::json out = input;
  if (out.is_object() && !error_key_.empty()) {
    jsoncons::json err_arr = jsoncons::json::array();
    for (const auto &err : errors) {
      err_arr.push_back(err);
    }
    out.insert_or_assign(error_key_, std::move(err_arr));
  }
  return out;
}

void StructuredParseStep::apply(Node node, std::vector<std::string> &values,
                                jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void StructuredParseStep::apply(Node, std::vector<std::string> &values,
                                jsoncons::json &dict, ExecutionContext &ctx) {
  parse_and_store(values, dict, objname_, strict_, insert_opts_, ctx,
                  &ExtractionMetrics::structured_parse_failures, true,
                  [this](std::string_view input) { return parse(input); });
}

namespace {

bool try_get_devalue_index(const jsoncons::json &v, int64_t &out_idx) {
  if (v.is_int64()) {
    out_idx = v.as<int64_t>();
    return true;
  }
  if (v.is_uint64()) {
    const uint64_t u = v.as<uint64_t>();
    if (u > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
      throw std::runtime_error("parse_devalue: index out of range");
    }
    out_idx = static_cast<int64_t>(u);
    return true;
  }
  return false;
}

jsoncons::json resolve_devalue_index(const jsoncons::json &pool, int64_t idx,
                                     std::vector<bool> &visiting,
                                     int depth = 0) {
  if (depth > xsel::common::MAX_JSON_DEPTH) {
    throw std::runtime_error("parse_devalue: maximum recursion depth exceeded");
  }
  if (idx < 0) {
    // devalue special negative indices: -1 undefined, -2 NaN, -3 Infinity,
    // -4 -Infinity, -5 -0, -6 hole
    if (idx == -5) {
      return jsoncons::json(0.0);
    }
    return jsoncons::json::null();
  }
  const size_t uidx = static_cast<size_t>(idx);
  if (uidx >= pool.size()) {
    throw std::runtime_error("parse_devalue: index out of range");
  }
  if (visiting[uidx]) {
    return jsoncons::json::null();
  }
  visiting[uidx] = true;
  struct Guard {
    std::vector<bool> &v;
    size_t i;
    ~Guard() { v[i] = false; }
  } guard{visiting, uidx};

  const auto &val = pool[uidx];
  if (val.is_object()) {
    jsoncons::json obj = jsoncons::json::object();
    for (const auto &kv : val.object_range()) {
      int64_t child_idx = 0;
      if (try_get_devalue_index(kv.value(), child_idx)) {
        obj.insert_or_assign(
            kv.key(),
            resolve_devalue_index(pool, child_idx, visiting, depth + 1));
      } else {
        obj.insert_or_assign(kv.key(), kv.value());
      }
    }
    return obj;
  }

  if (val.is_array()) {
    if (!val.empty() && val[0].is_string()) {
      const std::string tag = val[0].as_string();
      int64_t ref_idx = 0;
      if ((tag == "ShallowReactive" || tag == "Reactive" || tag == "Ref" ||
           tag == "ShallowRef") &&
          val.size() >= 2 && try_get_devalue_index(val[1], ref_idx)) {
        return resolve_devalue_index(pool, ref_idx, visiting, depth + 1);
      }
      if (tag == "Set") {
        jsoncons::json arr = jsoncons::json::array();
        for (size_t i = 1; i < val.size(); ++i) {
          int64_t elem_idx = 0;
          if (try_get_devalue_index(val[i], elem_idx)) {
            arr.push_back(
                resolve_devalue_index(pool, elem_idx, visiting, depth + 1));
          } else {
            arr.push_back(val[i]);
          }
        }
        return arr;
      }
      if (tag == "Map") {
        jsoncons::json obj = jsoncons::json::object();
        for (size_t i = 1; i + 1 < val.size(); i += 2) {
          int64_t k_idx = 0;
          jsoncons::json k = try_get_devalue_index(val[i], k_idx)
                                 ? resolve_devalue_index(pool, k_idx, visiting,
                                                         depth + 1)
                                 : val[i];
          int64_t v_idx = 0;
          jsoncons::json v = try_get_devalue_index(val[i + 1], v_idx)
                                 ? resolve_devalue_index(pool, v_idx, visiting,
                                                         depth + 1)
                                 : val[i + 1];
          std::string key_str =
              k.is_string() ? k.as_string() : k.to_string();
          obj.insert_or_assign(std::move(key_str), std::move(v));
        }
        return obj;
      }
      if (tag == "Date" || tag == "BigInt" || tag == "URL" ||
          tag == "URLSearchParams" || tag == "RegExp") {
        return val.size() >= 2 ? val[1] : jsoncons::json::null();
      }
    }

    jsoncons::json arr = jsoncons::json::array();
    for (const auto &elem : val.array_range()) {
      int64_t elem_idx = 0;
      if (try_get_devalue_index(elem, elem_idx)) {
        arr.push_back(
            resolve_devalue_index(pool, elem_idx, visiting, depth + 1));
      } else {
        arr.push_back(elem);
      }
    }
    return arr;
  }

  return val;
}

size_t find_balanced_bracket(std::string_view input, size_t bracket) {
  int depth = 0;
  bool in_str = false;
  bool esc = false;
  for (size_t i = bracket; i < input.size(); ++i) {
    const char c = input[i];
    if (esc) {
      esc = false;
      continue;
    }
    if (in_str) {
      if (c == '\\') {
        esc = true;
      } else if (c == '"') {
        in_str = false;
      }
      continue;
    }
    if (c == '"') {
      in_str = true;
    } else if (c == '[') {
      ++depth;
    } else if (c == ']') {
      --depth;
      if (depth == 0) {
        return i;
      }
    }
  }
  return std::string_view::npos;
}

std::string extract_rsc_stream(std::string_view input) {
  std::string stream;
  size_t pos = 0;
  bool found_push = false;
  constexpr std::string_view kPushPrefix = "__next_f.push(";
  while (pos < input.size()) {
    const size_t idx = input.find(kPushPrefix, pos);
    if (idx == std::string_view::npos) {
      break;
    }
    found_push = true;
    const size_t open_paren = idx + kPushPrefix.size();
    const size_t bracket = input.find('[', open_paren);
    if (bracket == std::string_view::npos) {
      pos = open_paren;
      continue;
    }
    const size_t end_bracket = find_balanced_bracket(input, bracket);
    if (end_bracket == std::string_view::npos) {
      break;
    }
    try {
      auto arr = jsoncons::json::parse(
          input.substr(bracket, end_bracket - bracket + 1));
      if (arr.is_array() && arr.size() >= 2 && arr[1].is_string()) {
        stream += arr[1].as_string();
      }
    } catch (const std::exception &) {
      // Ignore malformed push call and continue scanning.
    }
    pos = end_bracket + 1;
  }
  return found_push ? stream : std::string(input);
}

jsoncons::json parse_rsc_record(std::string_view payload) {
  if (payload.size() >= 2 && payload[0] == 'T') {
    const size_t comma = payload.find(',');
    if (comma != std::string_view::npos) {
      return jsoncons::json(std::string(payload.substr(comma + 1)));
    }
    return jsoncons::json(std::string(payload));
  }
  std::string_view json_candidate = payload;
  if (json_candidate.size() > 1 &&
      (json_candidate[0] == 'I' || json_candidate[0] == 'H' ||
       json_candidate[0] == 'E' || json_candidate[0] == 'M' ||
       json_candidate[0] == 'S') &&
      (json_candidate[1] == '[' || json_candidate[1] == '{' ||
       json_candidate[1] == '"')) {
    json_candidate.remove_prefix(1);
  }
  try {
    return jsoncons::json::parse(json_candidate);
  } catch (const std::exception &) {
    return jsoncons::json(std::string(payload));
  }
}

jsoncons::json resolve_rsc_refs(
    const jsoncons::json &val,
    const absl::flat_hash_map<std::string, jsoncons::json> &chunks,
    absl::flat_hash_set<std::string> &visiting, int depth = 0) {
  if (depth > xsel::common::MAX_JSON_DEPTH) {
    throw std::runtime_error("parse_rsc: maximum recursion depth exceeded");
  }
  if (val.is_string()) {
    const std::string &s = val.as_string();
    if (s.size() >= 2 && s[0] == '$') {
      std::string_view ref(s);
      ref.remove_prefix(1);
      if (!ref.empty() && (ref[0] == 'L' || ref[0] == '@')) {
        ref.remove_prefix(1);
      }
      auto it = chunks.find(ref);
      if (it != chunks.end() && visiting.find(ref) == visiting.end()) {
        visiting.emplace(ref);
        auto resolved =
            resolve_rsc_refs(it->second, chunks, visiting, depth + 1);
        visiting.erase(ref);
        return resolved;
      }
    }
    return val;
  }
  if (val.is_array()) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &el : val.array_range()) {
      arr.push_back(resolve_rsc_refs(el, chunks, visiting, depth + 1));
    }
    return arr;
  }
  if (val.is_object()) {
    jsoncons::json obj = jsoncons::json::object();
    for (const auto &kv : val.object_range()) {
      obj.insert_or_assign(
          kv.key(), resolve_rsc_refs(kv.value(), chunks, visiting, depth + 1));
    }
    return obj;
  }
  return val;
}

using xsel::common::trim_ws_sv;

std::unordered_map<std::string, std::string>
parse_m3u8_attrs(std::string_view attrs) {
  std::unordered_map<std::string, std::string> out;
  size_t i = 0;
  while (i < attrs.size()) {
    while (i < attrs.size() && (attrs[i] == ',' || attrs[i] == ' ')) {
      ++i;
    }
    const size_t eq = attrs.find('=', i);
    if (eq == std::string_view::npos) {
      break;
    }
    std::string key =
        absl::AsciiStrToUpper(trim_ws_sv(attrs.substr(i, eq - i)));
    i = eq + 1;
    std::string val;
    if (i < attrs.size() && attrs[i] == '"') {
      ++i;
      const size_t close = attrs.find('"', i);
      if (close == std::string_view::npos) {
        val = std::string(attrs.substr(i));
        i = attrs.size();
      } else {
        val = std::string(attrs.substr(i, close - i));
        i = close + 1;
      }
    } else {
      const size_t comma = attrs.find(',', i);
      if (comma == std::string_view::npos) {
        val = std::string(trim_ws_sv(attrs.substr(i)));
        i = attrs.size();
      } else {
        val = std::string(trim_ws_sv(attrs.substr(i, comma - i)));
        i = comma + 1;
      }
    }
    out.emplace(std::move(key), std::move(val));
  }
  return out;
}

std::string format_iv_128(uint64_t seq) {
  return absl::StrFormat("0x0000000000000000%016x", seq);
}

} // namespace

jsoncons::json ParseDevalueStep::parse(std::string_view input) const {
  auto pool = jsoncons::json::parse(input);
  if (!pool.is_array()) {
    throw std::runtime_error("parse_devalue: expected a JSON array");
  }
  if (pool.empty()) {
    return jsoncons::json::null();
  }
  std::vector<bool> visiting(pool.size(), false);
  return resolve_devalue_index(pool, 0, visiting);
}

jsoncons::json ParseRscStep::parse(std::string_view input) const {
  const std::string stream = extract_rsc_stream(input);
  absl::flat_hash_map<std::string, jsoncons::json> chunks;
  std::vector<std::string> order;
  size_t start = 0;
  while (start < stream.size()) {
    size_t end = stream.find('\n', start);
    if (end == std::string::npos) {
      end = stream.size();
    }
    const std::string_view line =
        trim_ws_sv(std::string_view(stream).substr(start, end - start));
    start = end + 1;
    if (line.empty()) {
      continue;
    }
    const size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) {
      continue;
    }
    std::string id(line.substr(0, colon));
    jsoncons::json parsed = parse_rsc_record(line.substr(colon + 1));
    if (chunks.find(id) == chunks.end()) {
      order.push_back(id);
    }
    chunks.insert_or_assign(std::move(id), std::move(parsed));
  }

  if (chunks.empty()) {
    throw std::runtime_error("parse_rsc: no Flight records found");
  }
  absl::flat_hash_set<std::string> visiting;
  auto it0 = chunks.find("0");
  if (it0 != chunks.end() && order.size() == 1) {
    visiting.insert("0");
    return resolve_rsc_refs(it0->second, chunks, visiting);
  }
  jsoncons::json out = jsoncons::json::object();
  for (const auto &id : order) {
    visiting.clear();
    visiting.insert(id);
    out.insert_or_assign(id, resolve_rsc_refs(chunks[id], chunks, visiting));
  }
  return out;
}

jsoncons::json ParseM3u8Step::parse(std::string_view input) const {
  bool has_header = false;
  bool has_hls_tag = false;
  bool is_master = false;
  bool end_list = false;
  uint64_t media_sequence = 0;
  uint64_t current_seq = 0;
  double target_duration = 0.0;
  int version = 0;
  std::string playlist_type;

  jsoncons::json keys = jsoncons::json::array();
  jsoncons::json segments = jsoncons::json::array();
  jsoncons::json variants = jsoncons::json::array();
  int current_key_idx = -1;
  std::string current_key_iv;

  bool has_pending_extinf = false;
  double pending_duration = 0.0;
  std::string pending_title;

  bool has_pending_variant = false;
  std::unordered_map<std::string, std::string> pending_variant_attrs;

  size_t pos = 0;
  while (pos < input.size()) {
    size_t end = input.find('\n', pos);
    if (end == std::string_view::npos) {
      end = input.size();
    }
    const std::string_view line = trim_ws_sv(input.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty()) {
      continue;
    }
    if (line == "#EXTM3U") {
      has_header = true;
    } else if (line.rfind("#EXT-X-VERSION:", 0) == 0) {
      has_hls_tag = true;
      (void)absl::SimpleAtoi(trim_ws_sv(line.substr(15)), &version);
    } else if (line.rfind("#EXT-X-TARGETDURATION:", 0) == 0) {
      has_hls_tag = true;
      (void)absl::SimpleAtod(trim_ws_sv(line.substr(22)), &target_duration);
    } else if (line.rfind("#EXT-X-MEDIA-SEQUENCE:", 0) == 0) {
      has_hls_tag = true;
      if (absl::SimpleAtoi(trim_ws_sv(line.substr(22)), &media_sequence)) {
        current_seq = media_sequence;
      }
    } else if (line.rfind("#EXT-X-PLAYLIST-TYPE:", 0) == 0) {
      has_hls_tag = true;
      playlist_type = std::string(trim_ws_sv(line.substr(21)));
    } else if (line == "#EXT-X-ENDLIST") {
      has_hls_tag = true;
      end_list = true;
    } else if (line.rfind("#EXT-X-KEY:", 0) == 0) {
      has_hls_tag = true;
      auto attrs = parse_m3u8_attrs(line.substr(11));
      jsoncons::json k = jsoncons::json::object();
      if (attrs.count("METHOD")) {
        k.insert_or_assign("method", attrs["METHOD"]);
      }
      if (attrs.count("URI")) {
        k.insert_or_assign("uri", attrs["URI"]);
      }
      if (attrs.count("IV")) {
        k.insert_or_assign("iv", attrs["IV"]);
        current_key_iv = attrs["IV"];
      } else {
        current_key_iv.clear();
      }
      if (attrs.count("KEYFORMAT")) {
        k.insert_or_assign("keyformat", attrs["KEYFORMAT"]);
      }
      current_key_idx = static_cast<int>(keys.size());
      keys.push_back(std::move(k));
    } else if (line.rfind("#EXTINF:", 0) == 0) {
      has_hls_tag = true;
      const std::string_view rest = line.substr(8);
      const size_t comma = rest.find(',');
      if (comma != std::string_view::npos) {
        (void)absl::SimpleAtod(trim_ws_sv(rest.substr(0, comma)),
                               &pending_duration);
        pending_title = std::string(trim_ws_sv(rest.substr(comma + 1)));
      } else {
        (void)absl::SimpleAtod(trim_ws_sv(rest), &pending_duration);
        pending_title.clear();
      }
      has_pending_extinf = true;
    } else if (line.rfind("#EXT-X-STREAM-INF:", 0) == 0) {
      has_hls_tag = true;
      is_master = true;
      pending_variant_attrs = parse_m3u8_attrs(line.substr(18));
      has_pending_variant = true;
    } else if (line[0] != '#') {
      if (has_pending_variant) {
        jsoncons::json v = jsoncons::json::object();
        v.insert_or_assign("uri", std::string(line));
        for (const auto &[ak, av] : pending_variant_attrs) {
          v.insert_or_assign(absl::AsciiStrToLower(ak), av);
        }
        variants.push_back(std::move(v));
        has_pending_variant = false;
        pending_variant_attrs.clear();
      } else {
        jsoncons::json seg = jsoncons::json::object();
        seg.insert_or_assign("uri", std::string(line));
        if (has_pending_extinf) {
          seg.insert_or_assign("duration", pending_duration);
          if (!pending_title.empty()) {
            seg.insert_or_assign("title", pending_title);
          }
        }
        seg.insert_or_assign("sequence", current_seq);
        if (current_key_idx >= 0) {
          seg.insert_or_assign("key_index", current_key_idx);
          seg.insert_or_assign("derived_iv", current_key_iv.empty()
                                               ? format_iv_128(current_seq)
                                               : current_key_iv);
        }
        segments.push_back(std::move(seg));
        ++current_seq;
        has_pending_extinf = false;
        pending_title.clear();
      }
    }
  }

  if ((!has_header && !has_hls_tag) || (segments.empty() && variants.empty())) {
    throw std::runtime_error("parse_m3u8: invalid m3u8 playlist");
  }

  jsoncons::json out = jsoncons::json::object();
  out.insert_or_assign("type", is_master ? "master" : "media");
  if (version > 0) {
    out.insert_or_assign("version", version);
  }
  if (!playlist_type.empty()) {
    out.insert_or_assign("playlist_type", playlist_type);
  }
  if (is_master) {
    out.insert_or_assign("variants", std::move(variants));
  } else {
    out.insert_or_assign("media_sequence", media_sequence);
    out.insert_or_assign("target_duration", target_duration);
    out.insert_or_assign("end_list", end_list);
    out.insert_or_assign("keys", std::move(keys));
    out.insert_or_assign("segments", std::move(segments));
  }
  return out;
}

} // namespace scraper
