#include "scraper/dsl/step_registry_internal.hpp"
#include <stdexcept>

namespace scraper::dsl::detail {

void register_core_steps(MethodRegistryMap &reg) {
  static constexpr std::pair<std::string_view, MethodHandler> kEntries[] = {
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
               fs.type = parse_query_value_type(as_enum_str(fv));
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
           finalize_field_spec(fs, has_sel, has_type, has_attr);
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
  };
  for (const auto &[k, v] : kEntries) {
    reg.emplace(k, v);
  }
}

} // namespace scraper::dsl::detail
