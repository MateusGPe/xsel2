#include "scraper/dsl/step_registry_internal.hpp"
#include <stdexcept>

namespace scraper::dsl::detail {

static void zero_arg_consume_all(ScraperBuilder &, const DslArgList &args,
                                 std::string_view) {
  args.max_positional_used = args.positional.size();
  for (const auto &[k, _] : args.named) {
    args.named_used.insert(k);
  }
}

#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
static float opt_float_arg(const DslArgList &args, size_t pos,
                           std::string_view name, float def) {
  const DslValue *v = find_arg(args, pos, name);
  if (!v || v->is_null()) {
    return def;
  }
  if (v->is_double()) {
    return static_cast<float>(v->get_double());
  }
  if (v->is_int()) {
    return static_cast<float>(v->get_int());
  }
  throw std::runtime_error(std::string(name) + " must be a number");
}

static uint32_t opt_u32_arg(const DslArgList &args, size_t pos,
                            std::string_view name, std::string_view method,
                            uint32_t def) {
  return static_cast<uint32_t>(
      opt_non_negative_size(args, pos, name, method, def));
}

static jsoncons::json opt_json_arg(const DslArgList &args, size_t pos,
                                   std::string_view name) {
  const DslValue *v = find_arg(args, pos, name);
  if (!v || v->is_null()) {
    return jsoncons::json::null();
  }
  if (v->is_string()) {
    return jsoncons::json::parse(v->get_string());
  }
  return dsl_value_to_json(*v);
}

static EidosContextSpec parse_eidos_context(const DslArgList &args,
                                            size_t ctx_pos,
                                            size_t merge_pos) {
  EidosContextSpec spec;
  spec.merge = opt_bool(args, merge_pos, "context_merge", true);
  if (const DslValue *v = find_arg(args, ctx_pos, "context");
      v && !v->is_null()) {
    if (v->is_object()) {
      spec.inline_overrides = dsl_value_to_json(*v);
    } else if (v->is_string()) {
      const std::string &s = v->get_string();
      auto it = std::find_if_not(s.begin(), s.end(), [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
      });
      if (it != s.end() && *it == '{') {
        spec.inline_overrides = jsoncons::json::parse(s);
      } else if (!s.empty()) {
        if (spec.merge) {
          spec.overlay_files.push_back(s);
        } else {
          spec.replace_file = s;
        }
      }
    } else {
      throw std::runtime_error("context must be an object or file path string");
    }
  }
  return spec;
}

static EidosDiagSpec parse_eidos_diag(const DslArgList &args,
                                      size_t strict_pos,
                                      size_t diag_key_pos,
                                      size_t diag_pos) {
  EidosDiagSpec spec;
  spec.strict = opt_bool(args, strict_pos, "strict", false);
  spec.diag_key = opt_str(args, diag_key_pos, "diag_key", "");
  if (const DslValue *v = find_arg(args, diag_pos, "diag");
      v && !v->is_null()) {
    spec.enabled = true;
    const jsoncons::json j =
        v->is_string() ? jsoncons::json::parse(v->get_string())
                       : dsl_value_to_json(*v);
    if (!j.is_object()) {
      throw std::runtime_error("diag must be an object");
    }
    if (j.contains("min_fill_rate")) {
      spec.min_required_fill_rate = j["min_fill_rate"].as<float>();
    }
    if (j.contains("min_type_conformance")) {
      spec.min_type_conformance = j["min_type_conformance"].as<float>();
    }
    if (j.contains("max_simhash_hamming")) {
      spec.max_simhash_hamming = j["max_simhash_hamming"].as<uint8_t>();
    }
    if (j.contains("min_records")) {
      spec.min_record_count = j["min_records"].as<uint32_t>();
    }
    if (j.contains("max_cardinality_drop")) {
      spec.max_cardinality_drop_ratio = j["max_cardinality_drop"].as<float>();
    }
  }
  return spec;
}

static EidosCssSpec parse_eidos_css(const DslArgList &args, size_t css_pos) {
  EidosCssSpec spec;
  if (const DslValue *v = find_arg(args, css_pos, "css");
      v && !v->is_null()) {
    const jsoncons::json j =
        v->is_string() ? jsoncons::json::parse(v->get_string())
                       : dsl_value_to_json(*v);
    if (!j.is_object()) {
      throw std::runtime_error("css must be an object");
    }
    if (j.contains("canonicalize")) {
      spec.canonicalize = j["canonicalize"].as<bool>();
    }
    if (j.contains("files") && j["files"].is_array()) {
      for (const auto &f : j["files"].array_range()) {
        spec.css_files.push_back(f.as_string());
      }
    }
    if (j.contains("inline") && j["inline"].is_array()) {
      for (const auto &c : j["inline"].array_range()) {
        spec.css_inline.push_back(c.as_string());
      }
    }
    if (j.contains("store")) {
      spec.css_store_file = j["store"].as_string();
    }
    if (j.contains("min_jaccard")) {
      spec.min_prop_jaccard = j["min_jaccard"].as<float>();
    }
    if (j.contains("max_hamming")) {
      spec.max_simhash_hamming = j["max_hamming"].as<uint8_t>();
    }
    if (j.contains("include_inline")) {
      spec.include_inline_styles = j["include_inline"].as<bool>();
    }
    if (j.contains("resolve_links")) {
      spec.resolve_local_links = j["resolve_links"].as<bool>();
    }
    if (j.contains("base_dir")) {
      spec.base_dir = j["base_dir"].as_string();
    }
    if (j.contains("detect_minified")) {
      spec.detect_minified = j["detect_minified"].as<bool>();
    }
  }
  return spec;
}

static EidosAblationSpec parse_eidos_ablation(const DslArgList &args,
                                              size_t pos) {
  EidosAblationSpec spec;
  if (const DslValue *v = find_arg(args, pos, "ablation");
      v && !v->is_null()) {
    const jsoncons::json j = dsl_value_to_json(*v);
    if (!j.is_object()) {
      throw std::runtime_error("ablation must be an object");
    }
    if (j.contains("wrapper_contraction")) {
      spec.enable_wrapper_contraction = j["wrapper_contraction"].as<bool>();
    }
    if (j.contains("dbscan")) {
      spec.enable_dbscan_clustering = j["dbscan"].as<bool>();
    }
    if (j.contains("token_lcs")) {
      spec.enable_token_lcs = j["token_lcs"].as<bool>();
    }
    if (j.contains("pta")) {
      spec.enable_partial_tree_alignment = j["pta"].as<bool>();
    }
    if (j.contains("minhash_lsh")) {
      spec.enable_minhash_lsh = j["minhash_lsh"].as<bool>();
    }
    if (j.contains("weighted_stm")) {
      spec.enable_weighted_stm = j["weighted_stm"].as<bool>();
    }
    if (j.contains("landmark_anchoring")) {
      spec.enable_landmark_anchoring = j["landmark_anchoring"].as<bool>();
    }
    if (j.contains("context_propagation")) {
      spec.enable_context_propagation = j["context_propagation"].as<bool>();
    }
    if (j.contains("apted")) {
      spec.enable_apted_alignment = j["apted"].as<bool>();
    }
    if (j.contains("apted_max_nodes")) {
      spec.apted_max_nodes = j["apted_max_nodes"].as<uint32_t>();
    }
    if (j.contains("disjunctive_schemas")) {
      spec.enable_disjunctive_schemas = j["disjunctive_schemas"].as<bool>();
    }
    if (j.contains("unordered_siblings")) {
      spec.enable_unordered_sibling_alignment =
          j["unordered_siblings"].as<bool>();
    }
    if (j.contains("robust_locators")) {
      spec.enable_robust_locators = j["robust_locators"].as<bool>();
    }
    if (j.contains("bipartite_slots")) {
      spec.enable_bipartite_slot_matching = j["bipartite_slots"].as<bool>();
    }
    if (j.contains("sais")) {
      spec.enable_sais_suffix_array = j["sais"].as<bool>();
    }
    if (j.contains("hdbscan")) {
      spec.enable_hdbscan_clustering = j["hdbscan"].as<bool>();
    }
    if (j.contains("multipage_exalg_trinity")) {
      spec.enable_multipage_exalg_trinity =
          j["multipage_exalg_trinity"].as<bool>();
    }
    if (j.contains("cetd")) {
      spec.enable_cetd_boilerplate_removal = j["cetd"].as<bool>();
    }
  }
  return spec;
}
#endif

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
                       opt_non_negative_size(args, 3, "min_text_len",
                                             "readability", 25));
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
         absl::flat_hash_map<std::string, std::string> headers;
         if (const DslValue *hv = find_arg(args, 3, "headers");
             hv && !hv->is_null()) {
           if (!hv->is_object()) {
             throw std::runtime_error(
                 "js_mock_fetch: 'headers' must be an object/dict");
           }
           for (const auto &[k, v] : hv->get_object()) {
             headers.insert_or_assign(k, as_str(v));
           }
         }
         b.JsMockFetch(as_str(require_arg(args, 0, "pattern", name)),
                       static_cast<int>(opt_int(args, 1, "status", 200)),
                       opt_str(args, 2, "body", ""), std::move(headers));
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
#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
      {"eidos_extract",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         EidosExtractSpec spec;
         spec.model_path = opt_str(args, 10, "model_path", "");
         if (const DslValue *model_arg = find_arg(args, 0, "model");
             model_arg && !model_arg->is_null()) {
           spec.model = model_arg->is_object()
                            ? dsl_value_to_json(*model_arg).to_string()
                            : as_str(*model_arg);
         } else if (spec.model_path.empty()) {
           (void)require_arg(args, 0, "model", name);
         }
         spec.key = opt_str(args, 1, "key", "");
         spec.normalize = opt_bool(args, 2, "normalize", false);
         spec.base_url = opt_str(args, 3, "base_url", "");
         spec.include_regions = opt_bool(args, 4, "include_regions", false);
         spec.bind = opt_json_arg(args, 5, "bind");
         spec.diag = parse_eidos_diag(args, 6, 7, 8);
         spec.css = parse_eidos_css(args, 9);
         spec.bipartite_slots = opt_bool(args, 11, "bipartite_slots", false);
         b.EidosExtract(std::move(spec));
       }},
      {"eidos_fit",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         EidosFitSpec spec;
         spec.key = opt_str(args, 0, "key", "");
         spec.mode = opt_str(args, 1, "mode", "auto");
         spec.top_k = opt_u32_arg(args, 2, "top_k", name, 1);
         spec.similarity = opt_float_arg(args, 3, "similarity", 0.65f);
         spec.simhash_hamming = static_cast<uint8_t>(
             opt_non_negative_size(args, 4, "simhash_hamming", name, 12));
         spec.min_entropy = opt_float_arg(args, 5, "min_entropy", 0.05f);
         spec.ignore_hashed_classes =
             opt_bool(args, 6, "ignore_hashed_classes", true);
         spec.keep_all_attrs = opt_bool(args, 7, "keep_all_attrs", false);
         spec.iterative_full_page =
             opt_bool(args, 8, "iterative_full_page", false);
         spec.dedup_mirror_attrs =
             opt_bool(args, 9, "dedup_mirror_attrs", true);
         if (const DslValue *sv = find_arg(args, 10, "seeds");
             sv && !sv->is_null()) {
           spec.wanted_seeds = as_str_list(*sv);
         }
         if (const DslValue *lv = find_arg(args, 11, "labeled_seeds");
             lv && !lv->is_null()) {
           if (!lv->is_object()) {
             throw std::runtime_error(
                 "eidos_fit labeled_seeds must be an object");
           }
           for (const auto &[k, val] : lv->get_object()) {
             spec.labeled_seeds[k] = as_str_list(val);
           }
         }
         spec.bind = opt_json_arg(args, 12, "bind");
         spec.normalize = opt_bool(args, 13, "normalize", false);
         spec.base_url = opt_str(args, 14, "base_url", "");
         spec.include_regions = opt_bool(args, 15, "include_regions", false);
         spec.context = parse_eidos_context(args, 16, 17);
         spec.diag = parse_eidos_diag(args, 18, 19, 20);
         spec.css = parse_eidos_css(args, 21);
         spec.ablation = parse_eidos_ablation(args, 22);
         spec.save_model_key = opt_str(args, 23, "save_model_key", "");
         spec.model_path = opt_str(args, 24, "model_path", "");
         spec.model_meta_path = opt_str(args, 25, "model_meta_path", "");
         spec.bipartite_slots = opt_bool(args, 26, "bipartite_slots", false);
         b.EidosFit(std::move(spec));
       }},
      {"eidos_auto",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         EidosAutoSpec spec;
         spec.model_id = opt_str(args, 0, "model_id", "");
         spec.key = opt_str(args, 1, "key", "");
         spec.mode = opt_str(args, 2, "mode", "auto");
         spec.top_k = opt_u32_arg(args, 3, "top_k", name, 1);
         spec.similarity = opt_float_arg(args, 4, "similarity", 0.65f);
         spec.simhash_hamming = static_cast<uint8_t>(
             opt_non_negative_size(args, 5, "simhash_hamming", name, 12));
         spec.min_entropy = opt_float_arg(args, 6, "min_entropy", 0.05f);
         spec.ignore_hashed_classes =
             opt_bool(args, 7, "ignore_hashed_classes", true);
         spec.keep_all_attrs = opt_bool(args, 8, "keep_all_attrs", false);
         spec.iterative_full_page =
             opt_bool(args, 9, "iterative_full_page", false);
         spec.dedup_mirror_attrs =
             opt_bool(args, 10, "dedup_mirror_attrs", true);
         if (const DslValue *sv = find_arg(args, 11, "seeds");
             sv && !sv->is_null()) {
           spec.wanted_seeds = as_str_list(*sv);
         }
         if (const DslValue *lv = find_arg(args, 12, "labeled_seeds");
             lv && !lv->is_null()) {
           if (!lv->is_object()) {
             throw std::runtime_error(
                 "eidos_auto labeled_seeds must be an object");
           }
           for (const auto &[k, val] : lv->get_object()) {
             spec.labeled_seeds[k] = as_str_list(val);
           }
         }
         spec.bind = opt_json_arg(args, 13, "bind");
         spec.normalize = opt_bool(args, 14, "normalize", false);
         spec.base_url = opt_str(args, 15, "base_url", "");
         spec.include_regions = opt_bool(args, 16, "include_regions", false);
         spec.bipartite_slots = opt_bool(args, 17, "bipartite_slots", false);
         spec.refit_on_drift = opt_bool(args, 18, "refit_on_drift", true);
         spec.max_refits = opt_u32_arg(args, 19, "max_refits", name, 3);
         spec.warmup_docs = opt_u32_arg(args, 20, "warmup_docs", name, 1);
         spec.context = parse_eidos_context(args, 21, 22);
         spec.diag = parse_eidos_diag(args, 23, 24, 25);
         spec.css = parse_eidos_css(args, 26);
         spec.ablation = parse_eidos_ablation(args, 27);
         spec.save_model_key = opt_str(args, 28, "save_model_key", "");
         spec.model_path = opt_str(args, 29, "model_path", "");
         spec.model_meta_path = opt_str(args, 30, "model_meta_path", "");
         b.EidosAuto(std::move(spec));
       }},
      {"eidos_inspect",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view) {
         EidosInspectSpec spec;
         if (const DslValue *model_arg = find_arg(args, 0, "model");
             model_arg && !model_arg->is_null()) {
           spec.model = model_arg->is_object()
                            ? dsl_value_to_json(*model_arg).to_string()
                            : as_str(*model_arg);
         }
         spec.key = opt_str(args, 1, "key", "");
         spec.model_id = opt_str(args, 2, "model_id", "");
         spec.model_path = opt_str(args, 3, "model_path", "");
         spec.normalize = opt_bool(args, 4, "normalize", false);
         spec.base_url = opt_str(args, 5, "base_url", "");
         spec.bipartite_slots = opt_bool(args, 6, "bipartite_slots", false);
         spec.css = parse_eidos_css(args, 7);
         b.EidosInspect(std::move(spec));
       }},
      {"eidos_distill",
       [](ScraperBuilder &b, const DslArgList &args, std::string_view name) {
         EidosDistillSpec spec;
         spec.key = opt_str(args, 0, "key", "");
         spec.format = opt_str(args, 1, "format", "html");
         spec.top_k = opt_u32_arg(args, 2, "top_k", name, 3);
         spec.max_instances = opt_u32_arg(args, 3, "max_instances", name, 2);
         spec.max_text = opt_u32_arg(args, 4, "max_text", name, 120);
         spec.max_bytes =
             opt_non_negative_size(args, 5, "max_bytes", name, 16384);
         spec.ignore_hashed_classes =
             opt_bool(args, 6, "ignore_hashed_classes", true);
         spec.context = parse_eidos_context(args, 7, 8);
         spec.css = parse_eidos_css(args, 9);
         spec.cetd = opt_bool(args, 10, "cetd", false);
         b.EidosDistill(std::move(spec));
       }},
#else
      {"eidos_extract",
       [](ScraperBuilder &, const DslArgList &, std::string_view) {
         throw std::runtime_error("xsel2 was built without XSEL_USE_EIDOS=ON");
       }},
      {"eidos_fit",
       [](ScraperBuilder &, const DslArgList &, std::string_view) {
         throw std::runtime_error("xsel2 was built without XSEL_USE_EIDOS=ON");
       }},
      {"eidos_auto",
       [](ScraperBuilder &, const DslArgList &, std::string_view) {
         throw std::runtime_error("xsel2 was built without XSEL_USE_EIDOS=ON");
       }},
      {"eidos_inspect",
       [](ScraperBuilder &, const DslArgList &, std::string_view) {
         throw std::runtime_error("xsel2 was built without XSEL_USE_EIDOS=ON");
       }},
      {"eidos_distill",
       [](ScraperBuilder &, const DslArgList &, std::string_view) {
         throw std::runtime_error("xsel2 was built without XSEL_USE_EIDOS=ON");
       }},
#endif
      // Portable no-op fallbacks for xsel_debug steps when XSEL_ENABLE_DEBUG_TRACE=OFF.
      // When xsel_debug is linked/initialized, it overrides these via register_external_dsl_step().
      {"trace", &zero_arg_consume_all},
      {"trace_on", &zero_arg_consume_all},
      {"trace_off", &zero_arg_consume_all},
      {"inspect_node", &zero_arg_consume_all},
      {"dump_slots", &zero_arg_consume_all},
      {"snapshot", &zero_arg_consume_all},
      {"diff", &zero_arg_consume_all},
      {"breakpoint", &zero_arg_consume_all},
      {"assert_not_empty", &zero_arg_consume_all},
      {"assert_match", &zero_arg_consume_all},
      {"assert_key", &zero_arg_consume_all},
  };
  for (const auto &[k, v] : kEntries) {
    reg.emplace(k, v);
  }
}

} // namespace scraper::dsl::detail
