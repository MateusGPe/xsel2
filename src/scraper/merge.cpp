#include "scraper/merge.hpp"
#include <span>
#include <stdexcept>

namespace scraper {

namespace {

void combine_values_as_array(jsoncons::json &existing,
                             jsoncons::json &&incoming) {
  if (existing.is_array()) {
    if (incoming.is_array()) {
      existing.reserve(existing.size() + incoming.size());
      for (auto &el : incoming.array_range()) {
        existing.push_back(std::move(el));
      }
    } else {
      existing.push_back(std::move(incoming));
    }
    return;
  }

  jsoncons::json arr = jsoncons::json::array();
  arr.reserve(1 + (incoming.is_array() ? incoming.size() : 1));
  arr.push_back(std::move(existing));
  if (incoming.is_array()) {
    for (auto &el : incoming.array_range()) {
      arr.push_back(std::move(el));
    }
  } else {
    arr.push_back(std::move(incoming));
  }
  existing = std::move(arr);
}

void assign_key_with_mode(jsoncons::json &obj, std::string_view key,
                          jsoncons::json &&value, InsertMode mode, int depth) {
  auto it = obj.find(key);
  if (it == obj.object_range().end()) {
    obj.insert_or_assign(std::string(key), std::move(value));
    return;
  }

  switch (mode) {
  case InsertMode::Overwrite:
    it->value() = std::move(value);
    break;
  case InsertMode::AppendToList:
    combine_values_as_array(it->value(), std::move(value));
    break;
  case InsertMode::Merge:
    if (it->value().is_object() && value.is_object()) {
      merge_into(it->value(), std::move(value), InsertMode::Merge, depth + 1);
    } else {
      combine_values_as_array(it->value(), std::move(value));
    }
    break;
  case InsertMode::Default:
  case InsertMode::UniqueSuffix: {
    std::string unique_key = xsel::common::next_unique_key(obj, key);
    obj.insert_or_assign(std::move(unique_key), std::move(value));
    break;
  }
  }
}

jsoncons::json &ensure_object_path(jsoncons::json &root,
                                   std::span<const std::string> segments) {
  jsoncons::json *cursor = &root;
  for (size_t i = 0; i + 1 < segments.size(); ++i) {
    const std::string &seg = segments[i];
    auto it = cursor->find(seg);
    if (it == cursor->object_range().end()) {
      it = cursor->insert_or_assign(seg, jsoncons::json::object()).first;
    } else if (!it->value().is_object()) {
      it->value() = jsoncons::json::object();
    }
    cursor = &it->value();
  }
  return *cursor;
}

} // namespace

std::vector<std::string> split_dict_path(std::string_view key,
                                         bool nested_path) {
  std::vector<std::string> segments;
  if (!nested_path) {
    segments.emplace_back(key);
    return segments;
  }

  std::string current;
  current.reserve(key.size());
  for (size_t i = 0; i < key.size(); ++i) {
    if (key[i] == '\\' && i + 1 < key.size() && key[i + 1] == '.') {
      current.push_back('.');
      ++i;
    } else if (key[i] == '.') {
      segments.push_back(std::move(current));
      current.clear();
    } else {
      current.push_back(key[i]);
    }
  }
  segments.push_back(std::move(current));
  return segments;
}

void insert_into_json(jsoncons::json &dest, std::string_view key,
                      jsoncons::json &&value, const InsertOptions &opts) {
  if (!opts.allow_empty && xsel::common::is_empty_json(value)) {
    return;
  }

  if (dest.is_null()) {
    dest = jsoncons::json::object();
  }

  if (dest.is_array()) {
    if (key.empty()) {
      dest.push_back(std::move(value));
    } else {
      jsoncons::json item = jsoncons::json::object();
      insert_into_json(item, key, std::move(value), opts);
      if (!item.empty()) {
        dest.push_back(std::move(item));
      }
    }
    return;
  }

  if (!dest.is_object()) {
    return;
  }

  const auto segments = split_dict_path(key, opts.nested_path);
  if (segments.empty()) {
    return;
  }
  xsel::common::check_json_depth(static_cast<int>(segments.size()),
                                 "insert_into_json");

  jsoncons::json &cursor = ensure_object_path(dest, segments);
  assign_key_with_mode(cursor, segments.back(), std::move(value), opts.mode,
                       static_cast<int>(segments.size()));
}

bool has_no_common_key(const jsoncons::json &obj1, const jsoncons::json &obj2) {
  if (!obj1.is_object() || !obj2.is_object()) {
    return true;
  }
  for (const auto &kv : obj1.object_range()) {
    if (obj2.contains(kv.key())) {
      return false;
    }
  }
  return true;
}

void preprocess_key_value(jsoncons::json &val, InsertMode mode, int depth) {
  xsel::common::check_json_depth(depth, "preprocess_key_value");

  if (val.is_array()) {
    for (auto &el : val.array_range()) {
      preprocess_key_value(el, mode, depth + 1);
    }
    return;
  }

  if (!val.is_object()) {
    return;
  }

  // Recurse into children first.
  for (auto &kv : val.object_range()) {
    preprocess_key_value(kv.value(), mode, depth + 1);
  }

  auto key_it = val.find("@key");
  auto val_it = val.find("@value");
  const auto end_it = val.object_range().end();
  const bool has_key = (key_it != end_it);
  const bool has_val = (val_it != end_it);
  if (!has_key && !has_val) {
    return;
  }

  if (has_key && has_val) {
    std::string k = xsel::common::json_to_string(key_it->value());
    jsoncons::json v = std::move(val_it->value());
    val.erase(key_it);
    val.erase("@value");
    if (!k.empty() && !xsel::common::is_empty_json(v)) {
      assign_key_with_mode(val, k, std::move(v), mode, depth + 1);
    }
  } else {
    if (has_key) {
      val.erase(key_it);
    }
    if (has_val) {
      val.erase(val_it);
    }
  }
}

void merge_into(jsoncons::json &dest, const jsoncons::json &other, int depth) {
  merge_into(dest, other, InsertMode::Default, depth);
}

void merge_into(jsoncons::json &dest, jsoncons::json &&other, int depth) {
  merge_into(dest, std::move(other), InsertMode::Default, depth);
}

void merge_into(jsoncons::json &dest, const jsoncons::json &other,
                InsertMode mode, int depth) {
  xsel::common::check_json_depth(depth, "merge_into");
  if (xsel::common::is_empty_json(other)) {
    return;
  }
  jsoncons::json copy = other;
  merge_into(dest, std::move(copy), mode, depth);
}

void merge_into(jsoncons::json &dest, jsoncons::json &&other, InsertMode mode,
                int depth) {
  xsel::common::check_json_depth(depth, "merge_into");

  if (xsel::common::is_empty_json(other)) {
    return;
  }

  preprocess_key_value(other, mode, depth + 1);
  if (xsel::common::is_empty_json(other)) {
    return;
  }

  if (dest.is_null()) {
    dest = std::move(other);
    return;
  }

  if (dest.is_object() && other.is_object()) {
    if (mode == InsertMode::Merge || has_no_common_key(dest, other)) {
      for (auto &kv : other.object_range()) {
        assign_key_with_mode(dest, kv.key(), std::move(kv.value()),
                             mode == InsertMode::Merge ? InsertMode::Merge
                                                       : mode,
                             depth + 1);
      }
    } else {
      combine_values_as_array(dest, std::move(other));
    }
    return;
  }

  if (dest.is_array()) {
    if (other.is_array()) {
      dest.reserve(dest.size() + other.size());
      for (auto &el : other.array_range()) {
        dest.push_back(std::move(el));
      }
    } else {
      dest.push_back(std::move(other));
    }
    return;
  }

  combine_values_as_array(dest, std::move(other));
}

void merge_item_at_path(jsoncons::json &dest,
                        const std::vector<std::string> &path_segments,
                        jsoncons::json &&item) {
  if (xsel::common::is_empty_json(item)) {
    return;
  }
  xsel::common::check_json_depth(static_cast<int>(path_segments.size()),
                                 "merge_item_at_path");

  if (dest.is_object() || dest.is_null()) {
    if (path_segments.empty()) {
      merge_into(dest, std::move(item));
      return;
    }
    if (dest.is_null()) {
      dest = jsoncons::json::object();
    }
    jsoncons::json &target = ensure_object_path(dest, path_segments);
    auto leaf = target.find(path_segments.back());
    if (leaf == target.object_range().end()) {
      leaf = target.insert_or_assign(path_segments.back(), jsoncons::json::null())
                 .first;
    }
    merge_into(leaf->value(), std::move(item),
               static_cast<int>(path_segments.size()));
    return;
  }

  if (dest.is_array()) {
    if (path_segments.empty()) {
      merge_into(dest, std::move(item));
      return;
    }
    preprocess_key_value(item);
    if (!xsel::common::is_empty_json(item)) {
      jsoncons::json wrapped = std::move(item);
      for (size_t i = path_segments.size(); i > 0; --i) {
        jsoncons::json obj = jsoncons::json::object();
        obj.insert_or_assign(path_segments[i - 1], std::move(wrapped));
        wrapped = std::move(obj);
      }
      merge_into(dest, std::move(wrapped));
    }
  }
}

} // namespace scraper
