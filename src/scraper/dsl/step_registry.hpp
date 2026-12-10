#pragma once

#include "scraper/dsl/value.hpp"
#include "scraper/scraper.hpp"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scraper::dsl {

using DslStepHandler = void (*)(ScraperBuilder &builder,
                                const DslArgList &args,
                                std::string_view invoked_name);

/// Registers (or overrides) a DSL method handler from an external module
/// such as `xsel_debug`.
void register_external_dsl_step(std::string_view name, DslStepHandler handler);

/// Dispatches a DSL method or alias by name onto `builder`.
/// Throws `std::runtime_error` if `name` is unknown or arguments are invalid.
void apply_dsl_method(ScraperBuilder &builder, std::string_view name,
                      const DslArgList &args);

/// Returns sorted list of all registered DSL method names (built-in + external).
[[nodiscard]] std::vector<std::string> list_dsl_methods();

/// Returns sorted list of (alias, canonical_name) pairs.
[[nodiscard]] std::vector<std::pair<std::string, std::string>>
list_dsl_aliases();

} // namespace scraper::dsl
