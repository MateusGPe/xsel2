#include "scraper/spec/spec_loader.hpp"
#include "scraper/dsl/step_registry.hpp"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace scraper::spec {

namespace {

using VarMap = absl::flat_hash_map<std::string, jsoncons::json>;

constexpr int kMaxSpecDepth = 256;

bool is_sink_step(std::string_view name) noexcept {
  return name == "set" || name == "as" || name == "append_to" ||
         name == "count" || name == "js_blocks" || name == "parse_js" ||
         name == "json_parse" || name == "json" || name == "csv_parse" ||
         name == "regex_groups" || name == "query_params";
}

std::string json_scalar_to_string(const jsoncons::json &v) {
  if (v.is_string()) {
    return v.as<std::string>();
  }
  if (v.is_bool()) {
    return v.as<bool>() ? "true" : "false";
  }
  if (v.is_int64()) {
    return std::to_string(v.as<int64_t>());
  }
  if (v.is_uint64()) {
    return std::to_string(v.as<uint64_t>());
  }
  if (v.is_double()) {
    return v.as<std::string>();
  }
  if (v.is_null()) {
    return "";
  }
  return v.to_string();
}

std::string interpolate_string(std::string_view raw, const VarMap &vars) {
  if (raw.find("${") == std::string_view::npos) {
    return std::string(raw);
  }
  std::string out;
  out.reserve(raw.size());
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '\\' && i + 2 < raw.size() && raw[i + 1] == '$' &&
        raw[i + 2] == '{') {
      out.push_back('$');
      continue;
    }
    if (raw[i] == '$' && i + 1 < raw.size() && raw[i + 1] == '{') {
      const size_t close = raw.find('}', i + 2);
      if (close == std::string_view::npos) {
        throw std::runtime_error(
            "Unterminated '${...}' interpolation in scraper spec");
      }
      const std::string_view name = raw.substr(i + 2, close - (i + 2));
      const auto it = vars.find(name);
      if (it == vars.end()) {
        throw std::runtime_error("Undefined variable in scraper spec: '" +
                                 std::string(name) + "'");
      }
      const std::string expanded = json_scalar_to_string(it->second);
      if (out.size() + expanded.size() > dsl::MAX_DSL_INTERPOLATED_LEN) {
        throw std::runtime_error(
            "String interpolation exceeds maximum allowed length");
      }
      out += expanded;
      i = close;
      continue;
    }
    out.push_back(raw[i]);
  }
  return out;
}

jsoncons::json resolve_vars(const jsoncons::json &node, const VarMap &vars,
                            int depth = 0) {
  if (depth > kMaxSpecDepth) {
    throw std::runtime_error("Maximum nesting depth exceeded in scraper spec");
  }
  if (vars.empty()) {
    return node;
  }
  if (node.is_string()) {
    return jsoncons::json(interpolate_string(node.as<std::string>(), vars));
  }
  if (node.is_array()) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &el : node.array_range()) {
      arr.push_back(resolve_vars(el, vars, depth + 1));
    }
    return arr;
  }
  if (node.is_object()) {
    if (node.size() == 1 && node.contains("$var")) {
      const std::string vname = node.at("$var").as<std::string>();
      const auto it = vars.find(vname);
      if (it == vars.end()) {
        throw std::runtime_error("Undefined variable in $var reference: '" +
                                 vname + "'");
      }
      return it->second;
    }
    jsoncons::json obj = jsoncons::json::object();
    for (const auto &kv : node.object_range()) {
      std::string key = interpolate_string(kv.key(), vars);
      obj.insert_or_assign(std::move(key),
                           resolve_vars(kv.value(), vars, depth + 1));
    }
    return obj;
  }
  return node;
}

bool is_single_list_arg_step(std::string_view name) noexcept {
  return name == "pick_keys" || name == "omit_keys" ||
         name == "extract_many" || name == "js_blocks" ||
         name == "extract_js_blocks" || name == "merge_keys" ||
         name == "strip_query" || name == "attr";
}

jsoncons::json dsl_value_to_json_lenient(const dsl::DslValue &v,
                                         int depth = 0) {
  if (depth > dsl::MAX_DSL_DEPTH) {
    throw std::runtime_error("Maximum nesting depth exceeded serializing DSL");
  }
  if (v.is_null()) {
    return jsoncons::json::null();
  }
  if (v.is_string()) {
    return jsoncons::json(v.get_string());
  }
  if (v.is_identifier()) {
    return jsoncons::json(v.get_identifier());
  }
  if (v.is_int()) {
    return jsoncons::json(v.get_int());
  }
  if (v.is_double()) {
    return jsoncons::json(v.get_double());
  }
  if (v.is_bool()) {
    return jsoncons::json(v.get_bool());
  }
  if (v.is_list()) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &el : v.get_list()) {
      arr.push_back(dsl_value_to_json_lenient(el, depth + 1));
    }
    return arr;
  }
  if (v.is_object()) {
    jsoncons::json obj = jsoncons::json::object();
    for (const auto &[k, val] : v.get_object()) {
      obj.insert_or_assign(k, dsl_value_to_json_lenient(val, depth + 1));
    }
    return obj;
  }
  return jsoncons::json::null();
}

dsl::DslArgList json_args_to_dsl(std::string_view step_name,
                                 const jsoncons::json &args_node) {
  dsl::DslArgList out;
  if (args_node.is_null()) {
    return out;
  }
  if (args_node.is_array()) {
    if (is_single_list_arg_step(step_name)) {
      out.positional.push_back(json_to_dsl_value(args_node));
      return out;
    }
    for (const auto &item : args_node.array_range()) {
      out.positional.push_back(json_to_dsl_value(item));
    }
    return out;
  }
  if (args_node.is_object()) {
    for (const auto &kv : args_node.object_range()) {
      if (kv.key() == "$args" && kv.value().is_array()) {
        for (const auto &item : kv.value().array_range()) {
          out.positional.push_back(json_to_dsl_value(item));
        }
      } else {
        out.named.emplace(kv.key(), json_to_dsl_value(kv.value()));
      }
    }
    return out;
  }
  out.positional.push_back(json_to_dsl_value(args_node));
  return out;
}

std::string opt_json_str(const jsoncons::json &obj, std::string_view key,
                         std::string def = "") {
  if (!obj.is_object() || !obj.contains(key)) {
    return def;
  }
  const auto &v = obj.at(key);
  if (v.is_null()) {
    return def;
  }
  return json_scalar_to_string(v);
}

bool opt_json_bool(const jsoncons::json &obj, std::string_view key,
                   bool def = false) {
  if (!obj.is_object() || !obj.contains(key)) {
    return def;
  }
  const auto &v = obj.at(key);
  if (v.is_null()) {
    return def;
  }
  return v.as<bool>();
}

void apply_spec_steps(ScraperBuilder &builder, const jsoncons::json &steps_node,
                      std::vector<SpecStep> &recorded, int depth);

std::vector<std::shared_ptr<Step>>
build_block_steps(const jsoncons::json &steps_node,
                  std::vector<SpecStep> &recorded_block, int depth) {
  if (!steps_node.is_array()) {
    throw std::runtime_error("Block 'steps' must be an array");
  }
  ScraperBuilder sub;
  sub.Select("");
  sub.set_in_block(true);
  apply_spec_steps(sub, steps_node, recorded_block, depth + 1);
  if (!sub.get_finalize_steps().empty() || sub.get_extractors().size() > 1) {
    throw std::runtime_error(
        "'finalize' or multiple extractors are not allowed inside a block");
  }
  return sub.get_extractors().front()->steps();
}

void apply_single_step(ScraperBuilder &builder, const jsoncons::json &entry,
                       std::vector<SpecStep> &recorded, int depth) {
  if (depth > kMaxSpecDepth) {
    throw std::runtime_error("Maximum nesting depth exceeded in steps");
  }
  if (entry.is_string()) {
    const std::string name = entry.as<std::string>();
    dsl::DslArgList args;
    dsl::apply_dsl_method(builder, name, args);
    recorded.push_back(SpecStep{name, jsoncons::json::null(), {}});
    return;
  }
  if (!entry.is_object() || entry.size() != 1) {
    throw std::runtime_error(
        "Each step must be a string name or a single-key object");
  }

  const auto kv = *entry.object_range().begin();
  const std::string name(kv.key());
  const jsoncons::json &val = kv.value();

  if (name == "tee" || name == "branch") {
    const jsoncons::json &sub_steps =
        val.is_object() && val.contains("steps") ? val.at("steps") : val;
    std::vector<SpecStep> block_rec;
    auto steps = build_block_steps(sub_steps, block_rec, depth);
    builder.Tee(std::move(steps));
    recorded.push_back(SpecStep{"tee", jsoncons::json::null(),
                                std::move(block_rec)});
    return;
  }

  if (name == "finalize") {
    const jsoncons::json &sub_steps =
        val.is_object() && val.contains("steps") ? val.at("steps") : val;
    std::vector<SpecStep> block_rec;
    auto steps = build_block_steps(sub_steps, block_rec, depth);
    builder.Finalize(std::move(steps));
    recorded.push_back(SpecStep{"finalize", jsoncons::json::null(),
                                std::move(block_rec)});
    return;
  }

  if (name == "each") {
    if (!val.is_object() || !val.contains("selector")) {
      throw std::runtime_error("'each' requires an object with 'selector'");
    }
    const std::string sel = opt_json_str(val, "selector");
    const std::string key = opt_json_str(val, "key");
    const jsoncons::json &sub_steps =
        val.contains("steps") ? val.at("steps") : jsoncons::json::array();
    std::vector<SpecStep> block_rec;
    auto steps = build_block_steps(sub_steps, block_rec, depth);
    builder.Each(sel, key, std::move(steps));
    jsoncons::json args_obj = jsoncons::json::object();
    args_obj.insert_or_assign("selector", sel);
    if (!key.empty()) {
      args_obj.insert_or_assign("key", key);
    }
    recorded.push_back(SpecStep{"each", std::move(args_obj),
                                std::move(block_rec)});
    return;
  }

  if (name == "when_exists" || name == "unless_exists") {
    if (!val.is_object() || !val.contains("selector")) {
      throw std::runtime_error("'" + name +
                               "' requires an object with 'selector'");
    }
    const std::string sel = opt_json_str(val, "selector");
    const jsoncons::json &sub_steps =
        val.contains("steps") ? val.at("steps") : jsoncons::json::array();
    std::vector<SpecStep> block_rec;
    auto steps = build_block_steps(sub_steps, block_rec, depth);
    builder.WhenExists(sel, std::move(steps), name == "unless_exists");
    jsoncons::json args_obj = jsoncons::json::object();
    args_obj.insert_or_assign("selector", sel);
    recorded.push_back(SpecStep{name, std::move(args_obj),
                                std::move(block_rec)});
    return;
  }

  if (name == "when_match") {
    if (!val.is_object() || !val.contains("pattern")) {
      throw std::runtime_error(
          "'when_match' requires an object with 'pattern'");
    }
    const std::string pat = opt_json_str(val, "pattern");
    const bool negate = opt_json_bool(val, "negate", false);
    std::optional<std::string> flags;
    if (val.contains("flags") && !val.at("flags").is_null()) {
      flags = opt_json_str(val, "flags");
    }
    const jsoncons::json &sub_steps =
        val.contains("steps") ? val.at("steps") : jsoncons::json::array();
    std::vector<SpecStep> block_rec;
    auto steps = build_block_steps(sub_steps, block_rec, depth);
    builder.WhenMatch(pat, std::move(steps), negate, flags);
    jsoncons::json args_obj = jsoncons::json::object();
    args_obj.insert_or_assign("pattern", pat);
    if (negate) {
      args_obj.insert_or_assign("negate", true);
    }
    if (flags.has_value()) {
      args_obj.insert_or_assign("flags", *flags);
    }
    recorded.push_back(SpecStep{"when_match", std::move(args_obj),
                                std::move(block_rec)});
    return;
  }

  dsl::DslArgList args = json_args_to_dsl(name, val);
  dsl::apply_dsl_method(builder, name, args);
  recorded.push_back(SpecStep{name, val, {}});
}

void apply_spec_steps(ScraperBuilder &builder, const jsoncons::json &steps_node,
                      std::vector<SpecStep> &recorded, int depth) {
  if (!steps_node.is_array()) {
    throw std::runtime_error("'steps' must be an array");
  }
  for (const auto &entry : steps_node.array_range()) {
    apply_single_step(builder, entry, recorded, depth);
  }
}

void apply_fields_map(ScraperBuilder &builder, const jsoncons::json &fields_obj,
                      std::vector<SpecStep> &recorded, int depth) {
  if (!fields_obj.is_object()) {
    throw std::runtime_error("'fields' must be an object mapping key -> spec");
  }
  jsoncons::json simple_fields = jsoncons::json::object();
  std::vector<std::pair<std::string, jsoncons::json>> pipeline_fields;

  for (const auto &kv : fields_obj.object_range()) {
    const std::string key(kv.key());
    const jsoncons::json &val = kv.value();
    if (val.is_object() && val.contains("steps")) {
      pipeline_fields.emplace_back(key, val);
    } else {
      simple_fields.insert_or_assign(key, val);
    }
  }

  if (!simple_fields.empty()) {
    dsl::DslArgList args;
    args.positional.push_back(json_to_dsl_value(simple_fields));
    dsl::apply_dsl_method(builder, "extract_fields", args);
    recorded.push_back(SpecStep{"extract_fields", simple_fields, {}});
  }

  for (const auto &[key, fobj] : pipeline_fields) {
    const std::string sel =
        fobj.contains("select") ? opt_json_str(fobj, "select")
                                : opt_json_str(fobj, "selector");
    const jsoncons::json &fsteps = fobj.at("steps");

    if (!sel.empty()) {
      std::vector<SpecStep> block_rec;
      ScraperBuilder sub;
      sub.Select("");
      sub.set_in_block(true);
      apply_spec_steps(sub, fsteps, block_rec, depth + 1);
      if (block_rec.empty() || !is_sink_step(block_rec.back().name)) {
        sub.Set(key);
        block_rec.push_back(SpecStep{"set", jsoncons::json(key), {}});
      }
      builder.Each(sel, "", sub.get_extractors().front()->steps());
      jsoncons::json args_obj = jsoncons::json::object();
      args_obj.insert_or_assign("selector", sel);
      recorded.push_back(SpecStep{"each", std::move(args_obj),
                                  std::move(block_rec)});
    } else {
      std::vector<SpecStep> field_rec;
      apply_spec_steps(builder, fsteps, field_rec, depth + 1);
      if (field_rec.empty() || !is_sink_step(field_rec.back().name)) {
        builder.Set(key);
        field_rec.push_back(SpecStep{"set", jsoncons::json(key), {}});
      }
      for (auto &st : field_rec) {
        recorded.push_back(std::move(st));
      }
    }
  }
}

std::string format_json_doc(const jsoncons::json &doc, bool pretty,
                            int indent) {
  std::string out;
  jsoncons::json_options opts;
  opts.indent_size(indent);
  if (pretty) {
    jsoncons::encode_json_pretty(doc, out, opts);
  } else {
    jsoncons::encode_json(doc, out, opts);
  }
  return out;
}

} // namespace

dsl::DslValue json_to_dsl_value(const jsoncons::json &j, int depth) {
  if (depth > dsl::MAX_DSL_DEPTH) {
    throw std::runtime_error("Maximum nesting depth exceeded converting JSON");
  }
  if (j.is_null()) {
    return dsl::DslValue(std::monostate{});
  }
  if (j.is_bool()) {
    return dsl::DslValue(j.as<bool>());
  }
  if (j.is_int64()) {
    const auto v = j.as<int64_t>();
    if (v >= std::numeric_limits<int>::min() &&
        v <= std::numeric_limits<int>::max()) {
      return dsl::DslValue(static_cast<int>(v));
    }
    return dsl::DslValue(static_cast<double>(v));
  }
  if (j.is_uint64()) {
    const auto v = j.as<uint64_t>();
    if (v <= static_cast<uint64_t>(std::numeric_limits<int>::max())) {
      return dsl::DslValue(static_cast<int>(v));
    }
    return dsl::DslValue(static_cast<double>(v));
  }
  if (j.is_double()) {
    return dsl::DslValue(j.as<double>());
  }
  if (j.is_string()) {
    return dsl::DslValue(j.as<std::string>());
  }
  if (j.is_array()) {
    std::vector<dsl::DslValue> items;
    items.reserve(j.size());
    for (const auto &el : j.array_range()) {
      items.push_back(json_to_dsl_value(el, depth + 1));
    }
    return dsl::DslValue(std::move(items));
  }
  if (j.is_object()) {
    dsl::DslValue::ObjectType obj;
    obj.reserve(j.size());
    for (const auto &kv : j.object_range()) {
      obj.emplace_back(std::string(kv.key()),
                       json_to_dsl_value(kv.value(), depth + 1));
    }
    return dsl::DslValue(std::move(obj));
  }
  return dsl::DslValue(std::monostate{});
}

jsoncons::json dsl_arg_list_to_json(const dsl::DslArgList &args) {
  if (args.positional.empty() && args.named.empty()) {
    return jsoncons::json::null();
  }
  if (args.named.empty()) {
    if (args.positional.size() == 1) {
      return dsl_value_to_json_lenient(args.positional[0]);
    }
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &v : args.positional) {
      arr.push_back(dsl_value_to_json_lenient(v));
    }
    return arr;
  }
  jsoncons::json obj = jsoncons::json::object();
  if (!args.positional.empty()) {
    jsoncons::json pos = jsoncons::json::array();
    for (const auto &v : args.positional) {
      pos.push_back(dsl_value_to_json_lenient(v));
    }
    obj.insert_or_assign("$args", std::move(pos));
  }
  std::vector<std::string> keys;
  keys.reserve(args.named.size());
  for (const auto &[k, _] : args.named) {
    keys.push_back(k);
  }
  std::sort(keys.begin(), keys.end());
  for (const auto &k : keys) {
    obj.insert_or_assign(k, dsl_value_to_json_lenient(args.named.at(k)));
  }
  return obj;
}

jsoncons::json spec_step_to_json(const SpecStep &step) {
  if (step.block.empty() && step.args.is_null()) {
    return jsoncons::json(step.name);
  }
  jsoncons::json obj = jsoncons::json::object();
  if (step.block.empty()) {
    obj.insert_or_assign(step.name, step.args);
    return obj;
  }
  jsoncons::json block_arr = jsoncons::json::array();
  for (const auto &sub : step.block) {
    block_arr.push_back(spec_step_to_json(sub));
  }
  if (step.args.is_null() &&
      (step.name == "tee" || step.name == "branch" ||
       step.name == "finalize")) {
    obj.insert_or_assign(step.name, std::move(block_arr));
    return obj;
  }
  jsoncons::json inner =
      step.args.is_object() ? step.args : jsoncons::json::object();
  inner.insert_or_assign("steps", std::move(block_arr));
  obj.insert_or_assign(step.name, std::move(inner));
  return obj;
}

jsoncons::json spec_to_json(const ScraperSpec &spec) {
  jsoncons::json doc = jsoncons::json::object();
  doc.insert_or_assign("version", spec.version);

  jsoncons::json exts = jsoncons::json::array();
  for (const auto &ext : spec.extractors) {
    jsoncons::json eobj = jsoncons::json::object();
    eobj.insert_or_assign("select", ext.selector);
    if (!ext.key.empty()) {
      eobj.insert_or_assign("key", ext.key);
    }
    jsoncons::json sarr = jsoncons::json::array();
    for (const auto &st : ext.steps) {
      sarr.push_back(spec_step_to_json(st));
    }
    eobj.insert_or_assign("steps", std::move(sarr));
    exts.push_back(std::move(eobj));
  }
  doc.insert_or_assign("extractors", std::move(exts));

  if (!spec.finalize.empty()) {
    jsoncons::json farr = jsoncons::json::array();
    for (const auto &st : spec.finalize) {
      farr.push_back(spec_step_to_json(st));
    }
    doc.insert_or_assign("finalize", std::move(farr));
  }
  return doc;
}

ScraperBuilder parse_scraper_json_node(const jsoncons::json &node,
                                       const VarMap &vars) {
  if (!node.is_object()) {
    throw std::runtime_error("Scraper spec must be a JSON/YAML object");
  }
  jsoncons::json resolved = resolve_vars(node, vars);
  ScraperBuilder builder;
  ScraperSpec spec;
  if (resolved.contains("version") && resolved.at("version").is_int64()) {
    spec.version = static_cast<int>(resolved.at("version").as<int64_t>());
  }

  // Top-level shorthand `fields:` (targets document root)
  if (resolved.contains("fields")) {
    builder.Select("", "");
    spec.record_extractor("", "");
    const bool prev_block = builder.in_block();
    builder.set_in_block(true);
    apply_fields_map(builder, resolved.at("fields"),
                     spec.extractors.back().steps, 0);
    builder.set_in_block(prev_block);
  }

  // Explicit `extractors:` list
  if (resolved.contains("extractors")) {
    const auto &exts = resolved.at("extractors");
    if (!exts.is_array()) {
      throw std::runtime_error("'extractors' must be an array");
    }
    for (const auto &e : exts.array_range()) {
      if (!e.is_object()) {
        throw std::runtime_error("Each extractor entry must be an object");
      }
      const std::string sel = opt_json_str(e, "select");
      const std::string key = opt_json_str(e, "key");
      builder.Select(sel, key);
      spec.record_extractor(sel, key);

      const bool prev_block = builder.in_block();
      builder.set_in_block(true);
      if (e.contains("fields")) {
        apply_fields_map(builder, e.at("fields"), spec.extractors.back().steps,
                         0);
      }
      if (e.contains("steps")) {
        apply_spec_steps(builder, e.at("steps"), spec.extractors.back().steps,
                         0);
      }
      builder.set_in_block(prev_block);
    }
  }

  // Top-level `steps:` list (implicit root extractor)
  if (resolved.contains("steps")) {
    if (builder.get_extractors().empty()) {
      builder.Select("", "");
      spec.record_extractor("", "");
    }
    const bool prev_block = builder.in_block();
    builder.set_in_block(true);
    apply_spec_steps(builder, resolved.at("steps"),
                     spec.extractors.back().steps, 0);
    builder.set_in_block(prev_block);
  }

  // Top-level `finalize:` steps (executed once after all extractors)
  if (resolved.contains("finalize")) {
    const auto &fin = resolved.at("finalize");
    if (!fin.is_array()) {
      throw std::runtime_error("'finalize' must be an array");
    }
    const bool prev_block = builder.in_block();
    builder.set_in_block(false);
    std::vector<SpecStep> fin_rec;
    auto fin_steps = build_block_steps(fin, fin_rec, 0);
    builder.Finalize(std::move(fin_steps));
    spec.finalize = std::move(fin_rec);
    builder.set_in_block(prev_block);
  }

  builder.set_spec(std::move(spec));
  return builder;
}

absl::flat_hash_map<std::string, ScraperBuilder>
parse_scrapers_json_node(const jsoncons::json &doc) {
  if (!doc.is_object()) {
    throw std::runtime_error("Top-level scraper spec must be an object");
  }

  VarMap vars;
  if (doc.contains("vars")) {
    const auto &vobj = doc.at("vars");
    if (!vobj.is_object()) {
      throw std::runtime_error("'vars' must be an object");
    }
    for (const auto &kv : vobj.object_range()) {
      vars.insert_or_assign(std::string(kv.key()),
                            resolve_vars(kv.value(), vars));
    }
  }

  absl::flat_hash_map<std::string, ScraperBuilder> out;
  if (doc.contains("scrapers")) {
    const auto &scrapers_node = doc.at("scrapers");
    if (!scrapers_node.is_object()) {
      throw std::runtime_error("'scrapers' must be an object");
    }
    for (const auto &kv : scrapers_node.object_range()) {
      out.insert_or_assign(std::string(kv.key()),
                           parse_scraper_json_node(kv.value(), vars));
    }
    return out;
  }

  out.insert_or_assign("default", parse_scraper_json_node(doc, vars));
  return out;
}

absl::flat_hash_map<std::string, ScraperBuilder>
parse_scrapers_json(std::string_view json_str) {
  jsoncons::json doc;
  try {
    doc = jsoncons::json::parse(json_str);
  } catch (const std::exception &e) {
    throw std::runtime_error(std::string("Failed to parse scraper JSON: ") +
                             e.what());
  }
  return parse_scrapers_json_node(doc);
}

ScraperBuilder parse_scraper_json(std::string_view json_str) {
  jsoncons::json doc;
  try {
    doc = jsoncons::json::parse(json_str);
  } catch (const std::exception &e) {
    throw std::runtime_error(std::string("Failed to parse scraper JSON: ") +
                             e.what());
  }
  if (doc.is_object() && doc.contains("scrapers")) {
    auto all = parse_scrapers_json_node(doc);
    if (all.size() == 1) {
      return std::move(all.begin()->second);
    }
    throw std::runtime_error(
        "JSON bundle contains multiple scrapers; use parse_scrapers_json()");
  }
  VarMap vars;
  if (doc.is_object() && doc.contains("vars") && doc.at("vars").is_object()) {
    for (const auto &kv : doc.at("vars").object_range()) {
      vars.insert_or_assign(std::string(kv.key()),
                            resolve_vars(kv.value(), vars));
    }
  }
  return parse_scraper_json_node(doc, vars);
}

std::string dump_scraper_json(const Scraper &scraper, bool pretty, int indent) {
  return format_json_doc(spec_to_json(scraper.spec()), pretty, indent);
}

std::string dump_scrapers_json(
    const absl::flat_hash_map<std::string, ScraperBuilder> &scrapers,
    bool pretty, int indent) {
  jsoncons::json doc = jsoncons::json::object();
  doc.insert_or_assign("version", 1);
  jsoncons::json map_obj = jsoncons::json::object();
  std::vector<std::string> names;
  names.reserve(scrapers.size());
  for (const auto &[k, _] : scrapers) {
    names.push_back(k);
  }
  std::sort(names.begin(), names.end());
  for (const auto &name : names) {
    map_obj.insert_or_assign(name, spec_to_json(scrapers.at(name).spec()));
  }
  doc.insert_or_assign("scrapers", std::move(map_obj));
  return format_json_doc(doc, pretty, indent);
}

} // namespace scraper::spec
