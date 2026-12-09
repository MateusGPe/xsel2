#include "scraper/dsl/step_registry_internal.hpp"
#include <stdexcept>

namespace scraper::dsl::detail {

void register_ext_steps(MethodRegistryMap &reg) {
  static constexpr std::pair<std::string_view, MethodHandler> kEntries[] = {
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
  for (const auto &[k, v] : kEntries) {
    reg.emplace(k, v);
  }
}

} // namespace scraper::dsl::detail
