#pragma once

#include "scraper/dsl/step_registry.hpp"
#include <absl/container/flat_hash_map.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scraper::dsl::detail {

using MethodHandler = void (*)(ScraperBuilder &, const DslArgList &,
                               std::string_view invoked_name);
using MethodRegistryMap = absl::flat_hash_map<std::string_view, MethodHandler>;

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
                               bool default_squish);
std::optional<std::string> opt_flags(const DslArgList &args, size_t idx);
xsel::query::JsonParseOptions parse_json_opts(const DslArgList &args,
                                              size_t start_idx);
xsel::query::CsvOptions parse_csv_opts(const DslArgList &args,
                                       size_t start_idx);

void register_core_steps(MethodRegistryMap &reg);
void register_ext_steps(MethodRegistryMap &reg);

} // namespace scraper::dsl::detail
