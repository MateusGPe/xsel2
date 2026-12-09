#pragma once

#include "scraper/merge.hpp"
#include <jsoncons/json.hpp>
#include <string_view>
#include <vector>

namespace scraper::type_detail {

[[nodiscard]] inline bool is_digit_char(char c) noexcept {
  return c >= '0' && c <= '9';
}

inline void write_typed_values_to_dict(jsoncons::json &dict, std::string_view key,
                                       std::vector<jsoncons::json> &&typed,
                                       const InsertOptions &opts) {
  if (typed.empty()) {
    return;
  }
  if (typed.size() == 1) {
    insert_into_json(dict, key, std::move(typed[0]), opts);
  } else {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(typed.size());
    for (auto &item : typed) {
      arr.push_back(std::move(item));
    }
    insert_into_json(dict, key, std::move(arr), opts);
  }
}

} // namespace scraper::type_detail
