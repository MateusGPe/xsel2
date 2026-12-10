#include "scraper/dsl/step_registry_internal.hpp"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>

namespace scraper::dsl {

namespace detail {

ParsedFindArgs parse_find_args(const DslArgList &args, std::string_view name,
                               bool default_squish) {
  ParsedFindArgs out;
  out.sel = as_str(require_arg(args, 0, "selector", name));
  const DslValue *type_arg = find_arg(args, 1, "type");
  const bool has_type = (type_arg && !type_arg->is_null());
  if (has_type) {
    out.type = parse_query_value_type(as_enum_str(*type_arg));
  }
  if (const DslValue *av = find_arg(args, 2, "attr"); av && !av->is_null()) {
    if (av->is_list()) {
      out.attrs = as_str_list(*av);
    } else {
      std::string s = as_str(*av);
      if (!s.empty()) {
        out.attrs.push_back(std::move(s));
      }
    }
  }
  if (!has_type && !out.attrs.empty()) {
    out.type = QueryAllStep::Type::Attribute;
  }
  out.squish = opt_bool(args, 3, "squish", default_squish);
  out.required = opt_bool(args, 4, "required", false);
  return out;
}

std::optional<std::string> opt_flags(const DslArgList &args, size_t idx) {
  if (const DslValue *fv = find_arg(args, idx, "flags"); fv && !fv->is_null()) {
    return as_str(*fv);
  }
  return std::nullopt;
}

xsel::query::JsonParseOptions parse_json_opts(const DslArgList &args,
                                              size_t start_idx) {
  xsel::query::JsonParseOptions opts;
  opts.allow_comments = opt_bool(args, start_idx, "allow_comments", false);
  opts.allow_trailing_comma =
      opt_bool(args, start_idx + 1, "allow_trailing_comma", false);
  opts.allow_inf_and_nan =
      opt_bool(args, start_idx + 2, "allow_inf_and_nan", false);
  opts.lossless_number =
      opt_bool(args, start_idx + 3, "lossless_number", false);
  opts.max_nesting_depth =
      opt_int(args, start_idx + 4, "max_nesting_depth", 1024);
  return opts;
}

xsel::query::CsvOptions parse_csv_opts(const DslArgList &args,
                                       size_t start_idx) {
  xsel::query::CsvOptions opts;
  opts.assume_header = opt_bool(args, start_idx, "assume_header", true);
  const std::string delim = opt_str(args, start_idx + 1, "delimiter", ",");
  opts.delimiter = delim.empty() ? ',' : delim[0];
  opts.trim = opt_bool(args, start_idx + 2, "trim", true);
  return opts;
}

} // namespace detail

namespace {

const absl::flat_hash_map<std::string_view, std::string_view> &
get_alias_map() {
  static const absl::flat_hash_map<std::string_view, std::string_view> aliases =
      {
          {"strip", "trim"},
          {"clean", "squish"},
          {"normalize_whitespace", "squish"},
          {"sub", "regex_replace"},
          {"grep", "regex_filter"},
          {"extract", "regex_extract"},
          {"as", "set"},
          {"limit", "first"},
          {"dedup", "unique"},
          {"extract_js_block", "js_block"},
          {"extract_js_blocks", "js_blocks"},
          {"json", "json_parse"},
          {"to_number", "parse_number"},
          {"url_join", "resolve_url"},
          {"inner_html", "html"},
          {"fields", "extract_fields"},
          {"cf_decode_email", "decode_cf_email"},
          {"str_reverse", "reverse_text"},
      };
  return aliases;
}

const detail::MethodRegistryMap &get_method_registry() {
  static const detail::MethodRegistryMap registry = []() {
    detail::MethodRegistryMap reg;
    detail::register_core_steps(reg);
    detail::register_ext_steps(reg);
    return reg;
  }();
  return registry;
}

std::shared_mutex &get_external_registry_mutex() {
  static std::shared_mutex mu;
  return mu;
}

absl::flat_hash_map<std::string, DslStepHandler> &get_external_registry() {
  static absl::flat_hash_map<std::string, DslStepHandler> ext_reg;
  return ext_reg;
}

} // namespace

void register_external_dsl_step(std::string_view name, DslStepHandler handler) {
  std::unique_lock<std::shared_mutex> lock(get_external_registry_mutex());
  if (handler == nullptr) {
    get_external_registry().erase(name);
    return;
  }
  get_external_registry().insert_or_assign(std::string(name), handler);
}

void apply_dsl_method(ScraperBuilder &builder, std::string_view name,
                      const DslArgList &args) {
  const auto &aliases = get_alias_map();
  const auto alias_it = aliases.find(name);
  const std::string_view canonical =
      (alias_it != aliases.end()) ? alias_it->second : name;

  DslStepHandler ext_handler = nullptr;
  {
    std::shared_lock<std::shared_mutex> lock(get_external_registry_mutex());
    const auto &ext_reg = get_external_registry();
    if (const auto ext_it = ext_reg.find(canonical); ext_it != ext_reg.end()) {
      ext_handler = ext_it->second;
    }
  }
  if (ext_handler != nullptr) {
    ext_handler(builder, args, name);
    validate_args_consumed(args, name);
    return;
  }

  const auto &reg = get_method_registry();
  const auto it = reg.find(canonical);
  if (it == reg.end()) {
    throw std::runtime_error("Unknown DSL method: " + std::string(name));
  }
  it->second(builder, args, name);
  validate_args_consumed(args, name);
}

std::vector<std::string> list_dsl_methods() {
  std::vector<std::string> out;
  const auto &reg = get_method_registry();
  out.reserve(reg.size());
  for (const auto &[k, _] : reg) {
    out.emplace_back(k);
  }
  {
    std::shared_lock<std::shared_mutex> lock(get_external_registry_mutex());
    for (const auto &[k, _] : get_external_registry()) {
      out.push_back(k);
    }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::vector<std::pair<std::string, std::string>> list_dsl_aliases() {
  const auto &aliases = get_alias_map();
  std::vector<std::pair<std::string, std::string>> out;
  out.reserve(aliases.size());
  for (const auto &[alias, canonical] : aliases) {
    out.emplace_back(std::string(alias), std::string(canonical));
  }
  std::sort(out.begin(), out.end(),
            [](const auto &a, const auto &b) { return a.first < b.first; });
  return out;
}

} // namespace scraper::dsl
