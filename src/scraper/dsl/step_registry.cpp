#include "scraper/dsl/step_registry.hpp"
#include <absl/container/flat_hash_map.h>
#include <array>
#include <optional>
#include <stdexcept>
#include <string>

namespace scraper::dsl {

namespace {

QueryAllStep::Type parse_value_type(std::string_view s) {
  static constexpr std::array<std::pair<std::string_view, QueryAllStep::Type>, 18>
      kMap = {{
          {"Value.Text", QueryAllStep::Type::Text},
          {"Text", QueryAllStep::Type::Text},
          {"text", QueryAllStep::Type::Text},
          {"Value.OwnText", QueryAllStep::Type::OwnText},
          {"OwnText", QueryAllStep::Type::OwnText},
          {"own_text", QueryAllStep::Type::OwnText},
          {"Value.Attribute", QueryAllStep::Type::Attribute},
          {"Attribute", QueryAllStep::Type::Attribute},
          {"attr", QueryAllStep::Type::Attribute},
          {"Value.ElementExists", QueryAllStep::Type::ElementExists},
          {"ElementExists", QueryAllStep::Type::ElementExists},
          {"exists", QueryAllStep::Type::ElementExists},
          {"Value.AttributeExists", QueryAllStep::Type::AttributeExists},
          {"AttributeExists", QueryAllStep::Type::AttributeExists},
          {"attr_exists", QueryAllStep::Type::AttributeExists},
          {"Value.Adjacent", QueryAllStep::Type::AdjacentText},
          {"Adjacent", QueryAllStep::Type::AdjacentText},
          {"adjacent", QueryAllStep::Type::AdjacentText},
      }};
  for (const auto &[name, val] : kMap) {
    if (s == name) {
      return val;
    }
  }
  throw std::runtime_error("Unknown Value enum in DSL: " + std::string(s));
}

template <auto Method>
void zero_arg_step(ScraperBuilder &b, const DslArgList &, std::string_view) {
  (b.*Method)();
}

template <auto Method>
void to_typed_step(ScraperBuilder &b, const DslArgList &args,
                   std::string_view) {
  std::optional<jsoncons::json> def;
  if (const DslValue *dv = find_arg(args, 1, "default_val");
      dv && !dv->is_null()) {
    def = dsl_value_to_json(*dv);
  }
  (b.*Method)(opt_str(args, 0, "key", ""), std::move(def), InsertOptions{});
}

template <auto Method>
void parse_format_step(ScraperBuilder &b, const DslArgList &args,
                       std::string_view) {
  (b.*Method)(opt_str(args, 0, "objname", ""), opt_bool(args, 1, "strict", true),
              InsertOptions{});
}

struct ParsedFindArgs {
  std::string sel;
  QueryAllStep::Type type = QueryAllStep::Type::Text;
  std::vector<std::string> attrs;
  bool squish = true;
  bool required = false;
};

ParsedFindArgs parse_find_args(const DslArgList &args, std::string_view name,
                               bool default_squish) {
  ParsedFindArgs out;
  out.sel = as_str(require_arg(args, 0, "selector", name));
  const DslValue *type_arg = find_arg(args, 1, "type");
  const bool has_type = (type_arg && !type_arg->is_null());
  if (has_type) {
    out.type = parse_value_type(as_enum_str(*type_arg));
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

using MethodHandler = void (*)(ScraperBuilder &, const DslArgList &,
                               std::string_view invoked_name);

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

const absl::flat_hash_map<std::string_view, MethodHandler> &
get_method_registry() {
  static const absl::flat_hash_map<std::string_view, MethodHandler> registry = {
      {"select",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &sel = require_arg(args, 0, "selector", name);
         b.Select(as_str(sel), opt_str(args, 1, "key", ""));
       }},
      {"text",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Text(opt_bool(args, 0, "own_text", false));
       }},
      {"attr",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &val = require_arg(args, 0, "attr_name", name);
         if (val.is_list()) {
           b.AttrFallback(as_str_list(val));
         } else {
           b.Attr(as_str(val));
         }
       }},
      {"find_all",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         auto f = parse_find_args(args, name, false);
         b.FindAll(f.sel, f.type, std::move(f.attrs), f.squish, f.required);
       }},
      {"find",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         auto f = parse_find_args(args, name, true);
         b.Find(f.sel, f.type, std::move(f.attrs), f.squish, f.required);
       }},
      {"closest",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Closest(as_str(require_arg(args, 0, "selector", name)),
                   opt_str(args, 1, "attr", ""),
                   opt_bool(args, 2, "own_text", false),
                   opt_bool(args, 3, "html", false),
                   opt_bool(args, 4, "include_self", true));
       }},
      {"parent",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Parent(opt_str(args, 0, "attr", ""),
                  opt_bool(args, 1, "own_text", false),
                  opt_bool(args, 2, "html", false));
       }},
      {"siblings",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Siblings(opt_str(args, 0, "selector", ""),
                    opt_str(args, 1, "direction", "all"),
                    opt_str(args, 2, "attr", ""),
                    opt_bool(args, 3, "own_text", false),
                    opt_bool(args, 4, "html", false));
       }},
      {"extract_fields",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &spec_val = require_arg(args, 0, "spec", name);
         if (!spec_val.is_object()) {
           throw std::runtime_error(
               "extract_fields: spec must be an object {key: selector_or_spec}");
         }
         std::vector<FieldSpec> specs;
         specs.reserve(spec_val.get_object().size());
         for (const auto &[k, val] : spec_val.get_object()) {
           FieldSpec fs;
           fs.key = k;
           if (!val.is_object()) {
             fs.selector_str = as_str(val);
             specs.push_back(std::move(fs));
             continue;
           }
           bool has_sel = false;
           bool has_type = false;
           bool has_attr = false;
           for (const auto &[fk, fv] : val.get_object()) {
             if (fk == "sel" || fk == "selector") {
               fs.selector_str = as_str(fv);
               has_sel = true;
             } else if (fk == "type") {
               fs.type = parse_value_type(as_enum_str(fv));
               has_type = true;
             } else if (fk == "attr") {
               if (!fv.is_null()) {
                 fs.attrs = as_str_list(fv);
                 has_attr = true;
               }
             } else if (fk == "squish") {
               fs.squish = as_bool(fv);
             } else if (fk == "trim") {
               fs.trim = as_bool(fv);
             } else if (fk == "first") {
               fs.first_only = as_bool(fv);
             } else if (fk == "cast" || fk == "as" || fk == "to") {
               fs.cast = parse_value_type_name(as_str(fv));
               fs.cast_explicit = true;
             } else if (fk == "default") {
               fs.default_val = dsl_value_to_json(fv);
             } else if (fk == "join") {
               if (!fv.is_null()) {
                 fs.join_delim = as_str(fv);
               }
             } else {
               throw std::runtime_error(
                   "extract_fields: unknown field option '" + fk + "' for '" +
                   k + "'");
             }
           }
           if (!has_sel) {
             throw std::runtime_error(
                 "extract_fields: missing 'sel' in field spec for '" + k + "'");
           }
           if (!has_type && has_attr) {
             fs.type = QueryAllStep::Type::Attribute;
           }
           specs.push_back(std::move(fs));
         }
         InsertOptions opts;
         opts.allow_empty = opt_bool(args, 1, "allow_empty", false);
         b.ExtractFields(std::move(specs), opts);
       }},
      {"trim", [](ScraperBuilder &b, const DslArgList &, std::string_view) {
        b.Trim();
      }},
      {"squish", [](ScraperBuilder &b, const DslArgList &, std::string_view) {
        b.Squish();
      }},
      {"lower", [](ScraperBuilder &b, const DslArgList &, std::string_view) {
        b.Lower();
      }},
      {"upper", [](ScraperBuilder &b, const DslArgList &, std::string_view) {
        b.Upper();
      }},
      {"unescape",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Unescape(opt_bool(args, 0, "url_decode", true));
       }},
      {"replace",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const bool via_mapping_kw = args.named.contains("mapping");
         const DslValue *first_arg = via_mapping_kw
                                         ? find_arg(args, 0, "mapping")
                                         : &require_arg(args, 0, "from", name);
         if (via_mapping_kw || first_arg->is_object()) {
           if (!first_arg->is_object()) {
             throw std::runtime_error("replace: mapping must be an object");
           }
           absl::flat_hash_map<std::string, std::string> mapping;
           const auto &obj = first_arg->get_object();
           mapping.reserve(obj.size());
           for (const auto &[k, v] : obj) {
             if (!v.is_string()) {
               throw std::runtime_error(
                   "replace: mapping values must be strings");
             }
             mapping.emplace(k, v.get_string());
           }
           b.Replace(mapping);
           return;
         }
         b.Replace(as_str(*first_arg), opt_str(args, 1, "to", ""),
                   opt_bool(args, 2, "first_only", false));
       }},
      {"split",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Split(as_str(require_arg(args, 0, "delimiter", name)),
                 opt_bool(args, 1, "keep_empty_parts", false));
       }},
      {"join",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Join(as_str(require_arg(args, 0, "delimiter", name)));
       }},
      {"prepend",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Prepend(as_str(require_arg(args, 0, "prefix", name)));
       }},
      {"append",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Append(as_str(require_arg(args, 0, "suffix", name)));
       }},
      {"drop_empty",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.DropEmpty(opt_bool(args, 0, "also_trim", true));
       }},
      {"substring",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const int start = as_int(require_arg(args, 0, "start_pos", name));
         std::optional<int> len;
         if (const DslValue *lv = find_arg(args, 1, "length");
             lv && !lv->is_null()) {
           len = as_int(*lv);
         }
         b.Substring(start, len);
       }},
      {"strip_comments",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.StripComments(opt_bool(args, 0, "multiline", true),
                         opt_bool(args, 1, "single_line", true));
       }},
      {"regex_replace",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &pat = require_arg(args, 0, "pattern", name);
         const auto &rep = require_arg(args, 1, "replacement", name);
         b.RegexReplace(as_str(pat), as_str(rep), opt_flags(args, 2));
       }},
      {"regex_filter",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &pat = require_arg(args, 0, "pattern", name);
         b.RegexFilter(as_str(pat), opt_bool(args, 1, "negate", false),
                       opt_flags(args, 2));
       }},
      {"regex_extract",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &pat = require_arg(args, 0, "pattern", name);
         b.RegexExtract(as_str(pat), opt_int(args, 1, "group_index", 0),
                        opt_flags(args, 2));
       }},
      {"regex_find_all",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &pat = require_arg(args, 0, "pattern", name);
         b.RegexFindAll(as_str(pat), opt_int(args, 1, "group_index", 0),
                        opt_flags(args, 2));
       }},
      {"regex_groups",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &pat = require_arg(args, 0, "pattern", name);
         b.RegexGroups(as_str(pat), opt_flags(args, 1),
                       opt_str(args, 2, "prefix", ""));
       }},
      {"regex_split",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &pat = require_arg(args, 0, "pattern", name);
         b.RegexSplit(as_str(pat), opt_bool(args, 1, "keep_empty", false),
                      opt_flags(args, 2));
       }},
      {"regex_count",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &pat = require_arg(args, 0, "pattern", name);
         b.RegexCount(as_str(pat), opt_flags(args, 1),
                      opt_str(args, 2, "key", ""));
       }},
      {"filter",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Filter(as_str_list(require_arg(args, 0, "patterns", name)));
       }},
      {"filter_all",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.FilterAll(as_str_list(require_arg(args, 0, "patterns", name)));
       }},
      {"set",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const DslValue &key_arg = require_arg(args, 0, "name", name);
         if (!key_arg.is_string()) {
           throw std::runtime_error(std::string(name) +
                                    "() requires a string key name");
         }
         const std::string key = key_arg.get_string();
         const std::string type_str = opt_str(args, 1, "type", "string");
         b.Set(key, InsertOptions{}, parse_value_type_name(type_str));
       }},
      {"append_to",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.AppendTo(as_str(require_arg(args, 0, "key", name)),
                    opt_bool(args, 1, "allow_empty", false));
       }},
      {"count",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Count(as_str(require_arg(args, 0, "dict_key", name)));
       }},
      {"first",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.First(opt_non_negative_size(args, 0, "count", name, 1));
       }},
      {"last",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Last(opt_non_negative_size(args, 0, "count", name, 1));
       }},
      {"nth",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Nth(as_non_negative_size(require_arg(args, 0, "index", name), name));
       }},
      {"slice",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Slice(
             as_non_negative_size(require_arg(args, 0, "start_index", name),
                                  name),
             as_non_negative_size(
                 require_arg(args, 1, "end_index_inclusive", name), name));
       }},
      {"unique",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Unique(opt_bool(args, 0, "preserve_order", true));
       }},
      {"default",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Default(as_str(require_arg(args, 0, "default_value", name)));
       }},
      {"js_block",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.JsBlock(opt_str(args, 0, "prefix", ""),
                   opt_bool(args, 1, "strict", false));
       }},
      {"js_blocks",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &first = require_arg(args, 0, "prefixes", name);
         std::vector<std::pair<std::string, std::string>> entries;
         if (first.is_object()) {
           entries.reserve(first.get_object().size());
           for (const auto &[k, v] : first.get_object()) {
             entries.emplace_back(k, as_str(v));
           }
         } else {
           for (const auto &p : as_str_list(first)) {
             if (p.size() > 1 && p.back() == '*') {
               std::string prefix = p.substr(0, p.size() - 1);
               std::string key = prefix;
               if (key.size() > 1 && key.back() == '_') {
                 key.pop_back();
               }
               entries.emplace_back(std::move(prefix), std::move(key));
             } else {
               entries.emplace_back(p, p);
             }
           }
         }
         if (const DslValue *al = find_arg(args, 1, "aliases");
             al && !al->is_null()) {
           if (!al->is_object()) {
             throw std::runtime_error(
                 "js_blocks: aliases must be an object {prefix: target_key}");
           }
           for (const auto &[k, v] : al->get_object()) {
             entries.emplace_back(k, as_str(v));
           }
         }
         b.JsBlocksAliased(std::move(entries),
                           opt_bool(args, 2, "strict", false));
       }},
      {"parse_js",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.ParseJs(as_str(require_arg(args, 0, "objname", name)),
                   opt_bool(args, 1, "simplify", true), {},
                   opt_bool(args, 2, "strict", false));
       }},
      {"flatten",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.Flatten();
       }},
      {"pick_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.PickKeys(as_str_list(require_arg(args, 0, "keys_to_keep", name)));
       }},
      {"omit_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.OmitKeys(as_str_list(require_arg(args, 0, "keys_to_remove", name)));
       }},
      {"rename_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const DslValue &mapping = require_arg(args, 0, "pairs", name);
         absl::flat_hash_map<std::string, std::string> rename_map;
         if (mapping.is_object()) {
           rename_map.reserve(mapping.get_object().size());
           for (const auto &[k, val] : mapping.get_object()) {
             rename_map.emplace(k, as_str(val));
           }
         } else {
           const auto pairs = as_str_list(mapping);
           if (pairs.size() % 2 != 0) {
             throw std::runtime_error(
                 "rename_keys() requires an object {old: new} or even-length "
                 "list [old, new, ...]");
           }
           rename_map.reserve(pairs.size() / 2);
           for (size_t i = 0; i < pairs.size(); i += 2) {
             rename_map.emplace(pairs[i], pairs[i + 1]);
           }
         }
         b.RenameKeys(std::move(rename_map));
       }},
      {"merge_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const DslValue &src_arg = require_arg(args, 0, "source_keys", name);
         if (!src_arg.is_list()) {
           throw std::runtime_error(
               "merge_keys() requires a list for 'source_keys'");
         }
         const DslValue &target_arg = require_arg(args, 1, "target_key", name);
         if (!target_arg.is_string()) {
           throw std::runtime_error(
               "merge_keys() requires a string for 'target_key'");
         }
         b.MergeKeys(as_str_list(src_arg), target_arg.get_string());
       }},
      {"sort_array",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.SortArray(opt_bool(args, 0, "ascending", true));
       }},
      {"deduplicate",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.Deduplicate();
       }},
      {"jmespath",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JmesPath(as_str(require_arg(args, 0, "expr", name)));
       }},
      {"jsonpath",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsonPath(as_str(require_arg(args, 0, "expr", name)));
       }},
      {"json_parse",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.JsonParse(opt_str(args, 0, "objname", ""), parse_json_opts(args, 1),
                     opt_bool(args, 6, "strict", true),
                     scraper::InsertOptions{},
                     opt_bool(args, 7, "lenient", false));
       }},
      {"json_dump",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.JsonDump(opt_bool(args, 0, "pretty", false),
                    opt_int(args, 1, "indent", 2),
                    opt_str(args, 2, "source_key", ""));
       }},
      {"csv_parse",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.CsvParse(opt_str(args, 0, "objname", ""), parse_csv_opts(args, 1),
                    opt_bool(args, 4, "strict", true));
       }},
      {"csv_dump",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.CsvDump(parse_csv_opts(args, 0), opt_str(args, 3, "source_key", ""));
       }},
      {"json_schema",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsonSchema(as_json_document(require_arg(args, 0, "schema", name)),
                      opt_bool(args, 1, "strict", true),
                      opt_str(args, 2, "error_key", "_schema_errors"));
       }},
      {"debug",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Debug(opt_str(args, 0, "prefix", "DEBUG: "),
                 opt_bool(args, 1, "print_dict", false),
                 opt_bool(args, 2, "print_node", false));
       }},
      {"parse_number",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ParseNumber(opt_str(args, 0, "decimal", "."),
                       opt_str(args, 1, "thousands", ","),
                       opt_bool(args, 2, "allow_float", true),
                       opt_str(args, 3, "key", ""), scraper::InsertOptions{},
                       opt_bool(args, 4, "compact", false),
                       opt_bool(args, 5, "si", false),
                       opt_bool(args, 6, "si_loose", false));
       }},
      {"parse_duration",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ParseDuration(opt_str(args, 0, "key", ""),
                         opt_str(args, 1, "unit", "seconds"));
       }},
      {"to_int", to_typed_step<&ScraperBuilder::ToInt>},
      {"to_float", to_typed_step<&ScraperBuilder::ToFloat>},
      {"to_bool", to_typed_step<&ScraperBuilder::ToBool>},
      {"cast_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &arg = require_arg(args, 0, "schema", name);
         absl::flat_hash_map<std::string, ValueType> schema;
         if (arg.is_object()) {
           const auto &obj = arg.get_object();
           schema.reserve(obj.size());
           for (const auto &[k, v] : obj) {
             if (!v.is_string()) {
               throw std::runtime_error(
                   "cast_keys: schema values must be type name strings");
             }
             schema.emplace(k, parse_value_type_name(v.get_string()));
           }
         } else {
           const jsoncons::json j = as_json_document(arg);
           if (!j.is_object()) {
             throw std::runtime_error("cast_keys: schema must be an object");
           }
           for (const auto &kv : j.object_range()) {
             if (!kv.value().is_string()) {
               throw std::runtime_error(
                   "cast_keys: schema values must be type name strings");
             }
             schema.emplace(kv.key(),
                            parse_value_type_name(kv.value().as_string_view()));
           }
         }
         b.CastKeys(std::move(schema));
       }},
      {"resolve_url",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.ResolveUrl(as_str(require_arg(args, 0, "base_url", name)));
       }},
      {"url_part",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.UrlPart(as_str(require_arg(args, 0, "part", name)));
       }},
      {"query_param",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.QueryParam(as_str(require_arg(args, 0, "name", name)),
                      opt_str(args, 1, "default_val", ""));
       }},
      {"strip_query",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         std::vector<std::string> keep;
         std::vector<std::string> drop;
         if (const DslValue *kp = find_arg(args, 0, "keep_params");
             kp && !kp->is_null()) {
           keep = as_str_list(*kp);
         }
         if (const DslValue *dp = find_arg(args, 1, "drop_params");
             dp && !dp->is_null()) {
           drop = as_str_list(*dp);
         }
         b.StripQuery(keep, drop);
       }},
      {"filter_urls",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         std::vector<std::string> allowed_domains;
         std::vector<std::string> blocked_domains;
         std::vector<std::string> allowed_schemes = {"http", "https"};
         if (const DslValue *ad = find_arg(args, 0, "allowed_domains");
             ad && !ad->is_null()) {
           allowed_domains = as_str_list(*ad);
         }
         if (const DslValue *bd = find_arg(args, 1, "blocked_domains");
             bd && !bd->is_null()) {
           blocked_domains = as_str_list(*bd);
         }
         if (const DslValue *as = find_arg(args, 2, "allowed_schemes");
             as && !as->is_null()) {
           allowed_schemes = as_str_list(*as);
         }
         b.FilterUrls(std::move(allowed_domains), std::move(blocked_domains),
                      std::move(allowed_schemes),
                      opt_str(args, 3, "same_origin_of", ""));
       }},
      {"slugify",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         std::optional<size_t> max_len;
         if (const DslValue *ml = find_arg(args, 1, "max_len");
             ml && !ml->is_null()) {
           max_len = opt_non_negative_size(args, 1, "max_len", name, 0);
         }
         b.Slugify(opt_str(args, 0, "separator", "-"), max_len);
       }},
      {"url_decode",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.UrlDecode(opt_bool(args, 0, "plus_as_space", false));
       }},
      {"url_encode",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.UrlEncode(opt_bool(args, 0, "space_as_plus", false));
       }},
      {"set_query_param",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &param = require_arg(args, 0, "name", name);
         const auto &val = require_arg(args, 1, "value", name);
         b.SetQueryParam(as_str(param), as_str(val));
       }},
      {"merge_query_params",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const DslValue &mapping = require_arg(args, 0, "params", name);
         if (!mapping.is_object()) {
           throw std::runtime_error(
               "merge_query_params() requires an object {name: value}");
         }
         std::vector<std::pair<std::string, std::string>> params;
         params.reserve(mapping.get_object().size());
         for (const auto &[k, val] : mapping.get_object()) {
           params.emplace_back(k, as_str(val));
         }
         b.MergeQueryParams(std::move(params));
       }},
      {"normalize_url",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.NormalizeUrl(opt_bool(args, 0, "sort_query", true),
                        opt_bool(args, 1, "strip_fragment", true),
                        opt_bool(args, 2, "strip_default_port", true));
       }},
      {"html",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Html(opt_bool(args, 0, "outer", false));
       }},
      {"outer_html",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.Html(true);
       }},
      {"tag_name",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.TagName();
       }},
      {"classes",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.Classes();
       }},
      {"attrs",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Attrs(opt_bool(args, 0, "data_only", false));
       }},
      {"strip_tags",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.StripTags();
       }},
      {"base64_encode",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Base64Encode(opt_bool(args, 0, "urlsafe", false));
       }},
      {"base64_decode",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Base64Decode(opt_bool(args, 0, "urlsafe", false));
       }},
      {"hash",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Hash(opt_str(args, 0, "algo", "fnv1a64"));
       }},
      {"truncate",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         (void)require_arg(args, 0, "max_len", name);
         const size_t max_len =
             opt_non_negative_size(args, 0, "max_len", name, 0);
         b.Truncate(max_len, opt_str(args, 1, "suffix", "..."));
       }},
      {"strip_control_chars",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.StripControlChars(opt_bool(args, 0, "keep_newlines", true));
       }},
      {"hex_encode",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.HexEncode();
       }},
      {"hex_decode",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.HexDecode(opt_bool(args, 0, "allow_0x_prefix", true));
       }},
      {"hmac_sha256",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.HmacSha256(as_str(require_arg(args, 0, "secret", name)));
       }},
      {"extract_many",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.ExtractMany(as_str_list(require_arg(args, 0, "patterns", name)),
                       opt_bool(args, 1, "unique", true));
       }},
      {"sort",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Sort(opt_bool(args, 0, "ascending", true),
                opt_bool(args, 1, "numeric", false));
       }},
      {"reverse",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.Reverse();
       }},
      {"zip_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.ZipKeys(as_str(require_arg(args, 0, "keys_key", name)),
                   as_str(require_arg(args, 1, "values_key", name)),
                   opt_str(args, 2, "target_key", ""));
       }},
      {"xpath",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.XPath(as_str(require_arg(args, 0, "expr", name)),
                 opt_str(args, 1, "attr", ""));
       }},
#ifdef XSEL_USE_XPATH3
      {"xpath3",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.XPath3(as_str(require_arg(args, 0, "expr", name)),
                  opt_str(args, 1, "attr", ""));
       }},
#endif
      {"table",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Table(opt_str(args, 0, "key", ""), opt_bool(args, 1, "header", true),
                 opt_bool(args, 2, "normalize_headers", false),
                 opt_bool(args, 3, "trim_cells", true));
       }},
      {"dl",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Dl(opt_str(args, 0, "key", ""),
              opt_bool(args, 1, "normalize_keys", false),
              opt_bool(args, 2, "trim_values", true),
              opt_bool(args, 3, "collapse_single", true));
       }},
      {"lists",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Lists(opt_str(args, 0, "key", ""),
                 opt_bool(args, 1, "nested", true));
       }},
      {"headings",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Headings(opt_str(args, 0, "key", ""),
                    opt_int(args, 1, "min_level", 1),
                    opt_int(args, 2, "max_level", 6));
       }},
      {"forms",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Forms(opt_str(args, 0, "key", ""),
                 opt_bool(args, 1, "include_hidden", true),
                 opt_bool(args, 2, "include_options", true),
                 opt_str(args, 3, "base_url", ""));
       }},
      {"microdata",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Microdata(opt_str(args, 0, "key", ""),
                     opt_bool(args, 1, "resolve_urls", false),
                     opt_str(args, 2, "base_url", ""),
                     scraper::InsertOptions{},
                     opt_str(args, 3, "format", "raw"));
       }},
      {"extract_links",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ExtractLinks(opt_str(args, 0, "key", ""),
                        opt_str(args, 1, "base_url", ""),
                        opt_bool(args, 2, "unique", true),
                        opt_bool(args, 3, "include_rel_links", true),
                        scraper::InsertOptions{},
                        opt_str(args, 4, "format", "raw"));
       }},
      {"extract_media",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ExtractMedia(opt_str(args, 0, "key", ""),
                        opt_str(args, 1, "base_url", ""),
                        opt_bool(args, 2, "parse_srcset", true));
       }},
      {"readability",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Readability(opt_str(args, 0, "key", ""),
                       opt_bool(args, 1, "include_html", false),
                       opt_bool(args, 2, "include_headings", true),
                       static_cast<size_t>(
                           std::max<int64_t>(0, opt_int(args, 3, "min_text_len", 25))));
       }},
      {"extract_meta",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ExtractMeta(opt_str(args, 0, "key", "meta"),
                       opt_bool(args, 1, "include_json_ld", true),
                       scraper::InsertOptions{},
                       opt_bool(args, 2, "index_json_ld", false),
                       opt_str(args, 3, "format", "raw"),
                       opt_bool(args, 4, "resolve_urls", false),
                       opt_str(args, 5, "base_url", ""));
       }},
      {"rdfa",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Rdfa(opt_str(args, 0, "key", ""),
                opt_bool(args, 1, "resolve_urls", false),
                opt_str(args, 2, "base_url", ""),
                scraper::InsertOptions{},
                opt_str(args, 3, "format", "spec"));
       }},
      {"microformats",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Microformats(opt_str(args, 0, "key", ""),
                        opt_str(args, 1, "base_url", ""),
                        scraper::InsertOptions{},
                        opt_str(args, 2, "format", "spec"));
       }},
      {"coins",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.Coins(opt_str(args, 0, "key", ""),
                 scraper::InsertOptions{},
                 opt_str(args, 1, "format", "spec"));
       }},
      {"format_metadata",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.FormatMetadata(opt_str(args, 0, "profile", "common"),
                          opt_str(args, 1, "source_key", "meta"),
                          opt_str(args, 2, "target_key", ""));
       }},
      {"parse_date",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ParseDate(opt_str(args, 0, "fmt", ""),
                     opt_str(args, 1, "output", "iso"),
                     opt_str(args, 2, "key", ""), opt_str(args, 3, "tz", "UTC"),
                     scraper::InsertOptions{}, opt_str(args, 4, "now", ""));
       }},
      {"format_date",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.FormatDate(opt_str(args, 0, "fmt", "%Y-%m-%dT%H:%M:%SZ"),
                      opt_str(args, 1, "tz", "UTC"),
                      opt_str(args, 2, "input_fmt", ""),
                      opt_str(args, 3, "key", ""));
       }},
      {"parse_price",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ParsePrice(opt_str(args, 0, "key", ""),
                      opt_str(args, 1, "prefix", ""),
                      opt_str(args, 2, "default_currency", ""));
       }},
      {"parse_bytes",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ParseBytes(opt_str(args, 0, "unit", "bytes"),
                      opt_str(args, 1, "key", ""));
       }},
      {"unicode_normalize",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.UnicodeNormalize(opt_str(args, 0, "form", "NFC"));
       }},
      {"strip_accents",
       [](ScraperBuilder &b, const DslArgList &, std::string_view) {
         b.StripAccents();
       }},
      {"fuzzy_filter",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         double threshold = 0.8;
         if (const DslValue *th = find_arg(args, 1, "threshold");
             th && !th->is_null()) {
           if (th->is_double()) {
             threshold = std::get<double>(th->value);
           } else if (th->is_int()) {
             threshold = static_cast<double>(std::get<int>(th->value));
           } else {
             throw std::runtime_error(
                 "fuzzy_filter: threshold must be a number");
           }
         }
         b.FuzzyFilter(as_str(require_arg(args, 0, "query", name)), threshold,
                       opt_str(args, 2, "algo", "jaro_winkler"),
                       opt_bool(args, 3, "case_sensitive", false),
                       opt_bool(args, 4, "sort_by_score", false));
       }},
      {"similarity",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Similarity(as_str(require_arg(args, 0, "query", name)),
                      opt_str(args, 1, "algo", "jaro_winkler"),
                      opt_bool(args, 2, "case_sensitive", false),
                      opt_str(args, 3, "key", ""));
       }},
      {"map_values",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &arg = require_arg(args, 0, "mapping", name);
         if (!arg.is_object()) {
           throw std::runtime_error("map_values: mapping must be an object");
         }
         absl::flat_hash_map<std::string, std::string> mapping;
         const auto &obj = arg.get_object();
         mapping.reserve(obj.size());
         for (const auto &[k, v] : obj) {
           mapping.emplace(k, v.is_string() ? v.get_string() : v.to_string());
         }
         std::optional<std::string> def;
         if (const DslValue *dv = find_arg(args, 1, "default_val");
             dv && !dv->is_null()) {
           def = as_str(*dv);
         }
         b.MapValues(std::move(mapping), std::move(def));
       }},
      {"save",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Save(as_str(require_arg(args, 0, "name", name)));
       }},
      {"restore",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.Restore(as_str(require_arg(args, 0, "name", name)));
       }},
      {"coalesce_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &mapping = require_arg(args, 0, "mapping", name);
         if (!mapping.is_object()) {
           throw std::runtime_error(
               "coalesce_keys: mapping must be an object {target: [src, ...]}");
         }
         std::vector<CoalesceKeysStep::Rule> rules;
         rules.reserve(mapping.get_object().size());
         for (const auto &[target, srcs] : mapping.get_object()) {
           rules.emplace_back(target, as_str_list(srcs));
         }
         b.CoalesceKeys(std::move(rules),
                        opt_bool(args, 1, "drop_sources", true));
       }},
      {"unflatten_keys",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.UnflattenKeys(opt_str(args, 0, "separator", "."));
       }},
      {"json_pointer",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsonPointer(as_str(require_arg(args, 0, "pointer", name)),
                       opt_str(args, 1, "key", ""));
       }},
      {"json_merge_patch",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsonMergePatch(as_str(require_arg(args, 0, "patch", name)));
       }},
      {"json_patch",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsonPatch(as_str(require_arg(args, 0, "patch", name)));
       }},
      {"group_by",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.GroupBy(as_str(require_arg(args, 0, "array_key", name)),
                   as_str(require_arg(args, 1, "by_key", name)),
                   opt_str(args, 2, "out_key", ""));
       }},
      {"query_params",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         const auto &mapping = require_arg(args, 0, "mapping", name);
         std::vector<QueryParamsStep::ParamMapping> pairs;
         if (mapping.is_object()) {
           pairs.reserve(mapping.get_object().size());
           for (const auto &[param_name, target_key] : mapping.get_object()) {
             pairs.emplace_back(param_name, as_str(target_key));
           }
         } else {
           for (const auto &p : as_str_list(mapping)) {
             pairs.emplace_back(p, p);
           }
         }
         b.QueryParams(std::move(pairs), opt_str(args, 1, "default_val", ""));
       }},
      {"skip_if_exists",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.SkipIfExists(as_str(require_arg(args, 0, "selector", name)));
       }},
      {"skip_if_empty", zero_arg_step<&ScraperBuilder::SkipIfEmpty>},
      {"abort_if_exists",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.AbortIfExists(as_str(require_arg(args, 0, "selector", name)),
                         opt_str(args, 1, "key", ""),
                         opt_str(args, 2, "reason", ""));
       }},
      {"unescape_html", zero_arg_step<&ScraperBuilder::UnescapeHtml>},
      {"parse_srcset",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ParseSrcset(opt_str(args, 0, "mode", "largest"));
       }},
      {"css_url", zero_arg_step<&ScraperBuilder::CssUrl>},
      {"decode_cf_email", zero_arg_step<&ScraperBuilder::DecodeCfEmail>},
      {"rot13", zero_arg_step<&ScraperBuilder::Rot13>},
      {"reverse_text", zero_arg_step<&ScraperBuilder::ReverseText>},
      {"visible_text", zero_arg_step<&ScraperBuilder::VisibleText>},
      {"parse_devalue", parse_format_step<&ScraperBuilder::ParseDevalue>},
      {"parse_rsc", parse_format_step<&ScraperBuilder::ParseRsc>},
      {"parse_m3u8", parse_format_step<&ScraperBuilder::ParseM3u8>},
      {"exec_scripts",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ExecScripts(opt_str(args, 0, "selector", "script"),
                       opt_bool(args, 1, "ignore_errors", false));
       }},
      {"eval_js",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.EvalJs(as_str(require_arg(args, 0, "code", name)),
                  opt_str(args, 1, "key", ""));
       }},
      {"js_mock",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         std::string path = as_str(require_arg(args, 0, "path", name));
         const DslValue &val = require_arg(args, 1, "value", name);
         b.JsMockValue(path, dsl_value_to_json(val));
       }},
      {"js_mock_fn",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsMockFn(as_str(require_arg(args, 0, "path", name)),
                    as_str(require_arg(args, 1, "code", name)));
       }},
      {"js_mock_fetch",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsMockFetch(as_str(require_arg(args, 0, "pattern", name)),
                       static_cast<int>(opt_int(args, 1, "status", 200)),
                       opt_str(args, 2, "body", ""));
       }},
      {"js_spy",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.JsSpy(as_str(require_arg(args, 0, "path", name)));
       }},
      {"js_debug",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.JsDebug(opt_str(args, 0, "key", ""));
       }},
      {"js_shim_state",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.JsShimState(opt_str(args, 0, "key", ""));
       }},
#ifdef XSEL_USE_AES
      {"decrypt_aes128",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         b.DecryptAes128(as_str(require_arg(args, 0, "key", name)),
                         opt_str(args, 1, "iv", ""),
                         opt_str(args, 2, "encoding", "raw"),
                         opt_bool(args, 3, "unpad", true));
       }},
#endif
#ifdef XSEL_USE_PHONE
      {"format_phone",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.FormatPhone(opt_str(args, 0, "default_country", "US"),
                       opt_str(args, 1, "style", "e164"),
                       opt_bool(args, 2, "drop_invalid", true));
       }},
      {"extract_phones",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         b.ExtractPhones(opt_str(args, 0, "default_country", "US"),
                         opt_str(args, 1, "style", "e164"),
                         opt_bool(args, 2, "deduplicate", true));
       }},
#endif
      // Portable no-op fallbacks for xsel_debug steps when XSEL_ENABLE_DEBUG_TRACE=OFF.
      // When xsel_debug is linked/initialized, it overrides these via register_external_dsl_step().
      {"trace",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"trace_on",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"trace_off",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"inspect_node",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"dump_slots",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"snapshot",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"diff",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"breakpoint",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"assert_not_empty",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"assert_match",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
      {"assert_key",
       [](ScraperBuilder &, const DslArgList &args, std::string_view) {
         args.max_positional_used = args.positional.size();
         for (const auto &[k, _] : args.named) {
           args.named_used.insert(k);
         }
       }},
  };
  return registry;
}

absl::flat_hash_map<std::string, DslStepHandler> &get_external_registry() {
  static absl::flat_hash_map<std::string, DslStepHandler> ext_reg;
  return ext_reg;
}

} // namespace

void register_external_dsl_step(std::string_view name, DslStepHandler handler) {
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

  const auto &ext_reg = get_external_registry();
  if (const auto ext_it = ext_reg.find(canonical); ext_it != ext_reg.end()) {
    ext_it->second(builder, args, name);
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

} // namespace scraper::dsl
