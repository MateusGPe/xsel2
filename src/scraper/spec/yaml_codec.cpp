#include "scraper/spec/yaml_codec.hpp"
#include "common/file_utils.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/spec/spec_loader.hpp"
#include <absl/strings/ascii.h>
#include <algorithm>
#include <filesystem>
#include <stdexcept>

#ifdef XSEL_USE_YAML
#include <fkYAML/node.hpp>
#endif

namespace scraper::spec {

namespace {

#ifdef XSEL_USE_YAML
jsoncons::json fkyaml_to_json(const fkyaml::node &node) {
  if (node.is_null()) {
    return jsoncons::json::null();
  }
  if (node.is_boolean()) {
    return jsoncons::json(node.get_value<bool>());
  }
  if (node.is_integer()) {
    return jsoncons::json(node.get_value<int64_t>());
  }
  if (node.is_float_number()) {
    return jsoncons::json(node.get_value<double>());
  }
  if (node.is_string()) {
    return jsoncons::json(node.get_value<std::string>());
  }
  if (node.is_sequence()) {
    jsoncons::json arr = jsoncons::json::array();
    for (const auto &el : node) {
      arr.push_back(fkyaml_to_json(el));
    }
    return arr;
  }
  if (node.is_mapping()) {
    jsoncons::json obj = jsoncons::json::object();
    for (auto it = node.begin(); it != node.end(); ++it) {
      const fkyaml::node &k = it.key();
      std::string key_str;
      if (k.is_string()) {
        key_str = k.get_value<std::string>();
      } else if (k.is_integer()) {
        key_str = std::to_string(k.get_value<int64_t>());
      } else if (k.is_boolean()) {
        key_str = k.get_value<bool>() ? "true" : "false";
      } else {
        key_str = fkyaml::node::serialize(k);
      }
      obj.insert_or_assign(std::move(key_str), fkyaml_to_json(*it));
    }
    return obj;
  }
  return jsoncons::json::null();
}

fkyaml::node json_to_fkyaml(const jsoncons::json &j) {
  if (j.is_null()) {
    return nullptr;
  }
  if (j.is_bool()) {
    return j.as<bool>();
  }
  if (j.is_int64()) {
    return j.as<int64_t>();
  }
  if (j.is_uint64()) {
    const auto u = j.as<uint64_t>();
    if (u <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
      return static_cast<int64_t>(u);
    }
    return static_cast<double>(u);
  }
  if (j.is_double()) {
    return j.as<double>();
  }
  if (j.is_string()) {
    return j.as<std::string>();
  }
  if (j.is_array()) {
    fkyaml::node::sequence_type seq;
    seq.reserve(j.size());
    for (const auto &el : j.array_range()) {
      seq.push_back(json_to_fkyaml(el));
    }
    return fkyaml::node(std::move(seq));
  }
  if (j.is_object()) {
    fkyaml::node::mapping_type map;
    for (const auto &kv : j.object_range()) {
      map.emplace(std::string(kv.key()), json_to_fkyaml(kv.value()));
    }
    return fkyaml::node(std::move(map));
  }
  return nullptr;
}
#endif

[[noreturn]] void throw_no_yaml() {
  throw std::runtime_error(
      "xsel2 was built without YAML support (-DXSEL_USE_YAML=OFF)");
}

} // namespace

bool has_yaml_support() noexcept {
#ifdef XSEL_USE_YAML
  return true;
#else
  return false;
#endif
}

jsoncons::json yaml_to_json(std::string_view yaml_str) {
#ifdef XSEL_USE_YAML
  try {
    const fkyaml::node root = fkyaml::node::deserialize(yaml_str);
    return fkyaml_to_json(root);
  } catch (const std::exception &e) {
    throw std::runtime_error(std::string("Failed to parse YAML: ") + e.what());
  }
#else
  (void)yaml_str;
  throw_no_yaml();
#endif
}

std::string json_to_yaml(const jsoncons::json &doc) {
#ifdef XSEL_USE_YAML
  try {
    return fkyaml::node::serialize(json_to_fkyaml(doc));
  } catch (const std::exception &e) {
    throw std::runtime_error(std::string("Failed to serialize YAML: ") +
                             e.what());
  }
#else
  (void)doc;
  throw_no_yaml();
#endif
}

absl::flat_hash_map<std::string, ScraperBuilder>
parse_scrapers_yaml(std::string_view yaml_str) {
  return parse_scrapers_json_node(yaml_to_json(yaml_str));
}

ScraperBuilder parse_scraper_yaml(std::string_view yaml_str) {
  const jsoncons::json doc = yaml_to_json(yaml_str);
  if (doc.is_object() && doc.contains("scrapers")) {
    auto all = parse_scrapers_json_node(doc);
    if (all.size() == 1) {
      return std::move(all.begin()->second);
    }
    throw std::runtime_error(
        "YAML bundle contains multiple scrapers; use parse_scrapers_yaml()");
  }
  return parse_scraper_json_node(doc);
}

std::string dump_scraper_yaml(const Scraper &scraper) {
  return json_to_yaml(spec_to_json(scraper.spec()));
}

std::string dump_scrapers_yaml(
    const absl::flat_hash_map<std::string, ScraperBuilder> &scrapers) {
  jsoncons::json doc = jsoncons::json::object();
  doc.insert_or_assign("version", 1);
  jsoncons::json map_obj = jsoncons::json::object();
  std::vector<std::string> names;
  names.reserve(scrapers.size());
  for (const auto &[k, _] : scrapers) {
    names.push_back(k);
  }
  std::sort(names.begin(), names.end());
  for (const auto &name : names) {
    map_obj.insert_or_assign(name, spec_to_json(scrapers.at(name).spec()));
  }
  doc.insert_or_assign("scrapers", std::move(map_obj));
  return json_to_yaml(doc);
}

absl::flat_hash_map<std::string, ScraperBuilder>
load_scrapers_file(const std::string &filepath) {
  std::string ext = std::filesystem::path(filepath).extension().string();
  absl::AsciiStrToLower(&ext);

  if (ext == ".json") {
    return parse_scrapers_json(xsel::common::read_file_bytes(filepath));
  }
  if (ext == ".yaml" || ext == ".yml") {
    return parse_scrapers_yaml(xsel::common::read_file_bytes(filepath));
  }

  dsl::DslParser parser;
  return parser.parse_file(filepath);
}

} // namespace scraper::spec
