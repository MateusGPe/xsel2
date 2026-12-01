#pragma once

#ifdef XSEL_USE_PHONE

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xsel::phone {

enum class Style { E164, International, National, Digits };

[[nodiscard]] Style parse_style(std::string_view style);

[[nodiscard]] std::optional<std::string>
format_phone(std::string_view input, std::string_view default_country = "US",
             Style style = Style::E164);

[[nodiscard]] std::vector<std::string>
extract_phones(std::string_view text, std::string_view default_country = "US",
               Style style = Style::E164, bool deduplicate = true);

} // namespace xsel::phone

#endif // XSEL_USE_PHONE
