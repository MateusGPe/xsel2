#include "common/number_parse.hpp"
#include "common/string_utils.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/container/flat_hash_map.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <cctype>
#include <charconv>
#include <vector>

namespace scraper {

using namespace xml_helpers;
using xml_helpers::add_or_append_json;
using xml_helpers::push_element_children_reverse;
using xml_helpers::split_ws_tokens;
using xsel::common::trim_ws;

namespace {
std::vector<std::string> split_ws(std::string_view s) {
  const auto views = split_ws_tokens(s);
  std::vector<std::string> out;
  out.reserve(views.size());
  for (std::string_view v : views) {
    out.emplace_back(v);
  }
  return out;
}
} // namespace

namespace { constexpr int kMaxMf2Depth = 64; }

namespace {

using PrefixMap = absl::flat_hash_map<std::string, std::string>;

PrefixMap default_rdfa_prefixes() {
  return {
      {"schema", "http://schema.org/"},
      {"og", "http://ogp.me/ns#"},
      {"dc", "http://purl.org/dc/terms/"},
      {"dcterms", "http://purl.org/dc/terms/"},
      {"foaf", "http://xmlns.com/foaf/0.1/"},
      {"xsd", "http://www.w3.org/2001/XMLSchema#"},
      {"rdf", "http://www.w3.org/1999/02/22-rdf-syntax-ns#"},
      {"rdfs", "http://www.w3.org/2000/01/rdf-schema#"},
      {"owl", "http://www.w3.org/2002/07/owl#"},
      {"skos", "http://www.w3.org/2004/02/skos/core#"},
      {"cc", "http://creativecommons.org/ns#"},
      {"vcard", "http://www.w3.org/2006/vcard/ns#"},
      {"sioc", "http://rdfs.org/sioc/ns#"},
  };
}

void parse_rdfa_prefixes(std::string_view raw, PrefixMap &prefixes) {
  auto tokens = split_ws(raw);
  for (size_t i = 0; i + 1 < tokens.size(); i += 2) {
    std::string p = tokens[i];
    if (!p.empty() && p.back() == ':') {
      p.pop_back();
      prefixes[p] = tokens[i + 1];
    }
  }
}

std::string expand_rdfa_term(std::string_view term, std::string_view vocab,
                             const PrefixMap &prefixes) {
  if (term.empty()) {
    return {};
  }
  if (absl::StartsWith(term, "http://") ||
      absl::StartsWith(term, "https://") || absl::StartsWith(term, "urn:") ||
      absl::StartsWith(term, "_:")) {
    return std::string(term);
  }
  size_t colon = term.find(':');
  if (colon != std::string_view::npos) {
    std::string prefix(term.substr(0, colon));
    std::string_view local = term.substr(colon + 1);
    if (auto it = prefixes.find(prefix); it != prefixes.end()) {
      return it->second + std::string(local);
    }
    return std::string(term);
  }
  if (!vocab.empty()) {
    return std::string(vocab) + std::string(term);
  }
  return std::string(term);
}

std::string short_rdfa_name(std::string_view iri) {
  size_t hash = iri.rfind('#');
  size_t slash = iri.rfind('/');
  size_t pos = std::string_view::npos;
  if (hash != std::string_view::npos && slash != std::string_view::npos) {
    pos = std::max(hash, slash);
  } else if (hash != std::string_view::npos) {
    pos = hash;
  } else {
    pos = slash;
  }
  if (pos != std::string_view::npos && pos + 1 < iri.size()) {
    return std::string(iri.substr(pos + 1));
  }
  return std::string(iri);
}

void add_rdfa_prop(jsoncons::json &obj, std::string_view key,
                   jsoncons::json val) {
  add_or_append_json(obj, key, std::move(val));
}

// uses xml_helpers::maybe_resolve_url

jsoncons::json rdfa_node_to_common(const jsoncons::json &node) {
  if (node.is_object()) {
    if (node.contains("@value") && node.size() <= 2) {
      return node["@value"];
    }
    jsoncons::json out = jsoncons::json::object();
    for (const auto &kv : node.object_range()) {
      std::string k = kv.key();
      if (k == "@id") {
        out.insert_or_assign("id", kv.value());
      } else if (k == "@reverse") {
        out.insert_or_assign("reverse", rdfa_node_to_common(kv.value()));
      } else if (k == "@type") {
        if (kv.value().is_string()) {
          out.insert_or_assign("type", short_rdfa_name(kv.value().as_string()));
        } else if (kv.value().is_array()) {
          jsoncons::json arr = jsoncons::json::array();
          for (const auto &t : kv.value().array_range()) {
            arr.push_back(t.is_string() ? jsoncons::json(short_rdfa_name(t.as_string()))
                                        : t);
          }
          out.insert_or_assign("type", std::move(arr));
        }
      } else {
        std::string short_k = short_rdfa_name(k);
        if (kv.value().is_array()) {
          jsoncons::json arr = jsoncons::json::array();
          for (const auto &el : kv.value().array_range()) {
            arr.push_back(rdfa_node_to_common(el));
          }
          out.insert_or_assign(short_k, std::move(arr));
        } else {
          out.insert_or_assign(short_k, rdfa_node_to_common(kv.value()));
        }
      }
    }
    return out;
  }
  return node;
}

} // namespace

void RdfaStep::apply(Node node, std::vector<std::string> &values,
                     jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  jsoncons::json items = jsoncons::json::array();
  int blank_counter = 0;

  auto walk_rdfa = [&](auto &self, lxq::NativeNodePtr el, std::string_view parent_vocab,
                       const PrefixMap &parent_prefixes,
                       jsoncons::json *current_subj, int depth) -> void {
    if (!is_element(el) || depth > kMaxMf2Depth) {
      return;
    }

    std::string local_vocab;
    std::string_view vocab = parent_vocab;
    if (has_attr(el, "vocab")) {
      local_vocab = trim_ws(get_attr_str(el, "vocab"));
      vocab = local_vocab;
    }
    std::optional<PrefixMap> local_prefixes;
    if (has_attr(el, "prefix")) {
      local_prefixes.emplace(parent_prefixes);
      parse_rdfa_prefixes(get_attr_str(el, "prefix"), *local_prefixes);
    }
    const PrefixMap &prefixes =
        local_prefixes ? *local_prefixes : parent_prefixes;

    bool has_typeof = has_attr(el, "typeof");
    bool has_about = has_attr(el, "about");
    bool has_resource = has_attr(el, "resource");
    bool has_prop = has_attr(el, "property");
    bool has_rel = has_attr(el, "rel");
    bool has_rev = has_attr(el, "rev");

    auto extract_literal_val = [&](lxq::NativeNodePtr target) -> jsoncons::json {
      std::string raw;
      if (has_attr(target, "content")) {
        raw = trim_ws(get_attr_str(target, "content"));
      } else if (tag_equals_ci(target, "time") && has_attr(target, "datetime")) {
        raw = trim_ws(get_attr_str(target, "datetime"));
      } else if ((tag_equals_ci(target, "a") || tag_equals_ci(target, "link") ||
                  tag_equals_ci(target, "area")) &&
                 has_attr(target, "href") && !has_typeof) {
        raw = maybe_resolve_url(trim_ws(get_attr_str(target, "href")),
                                 resolve_urls_, base_url_);
      } else if ((tag_equals_ci(target, "img") || tag_equals_ci(target, "audio") ||
                  tag_equals_ci(target, "video") ||
                  tag_equals_ci(target, "source")) &&
                 has_attr(target, "src") && !has_typeof) {
        raw = maybe_resolve_url(trim_ws(get_attr_str(target, "src")),
                                 resolve_urls_, base_url_);
      } else if (has_resource && !has_typeof) {
        raw = maybe_resolve_url(trim_ws(get_attr_str(target, "resource")),
                                 resolve_urls_, base_url_);
      } else {
        raw = normalizeHtmlText(lxq::dom::nodeContent(target));
      }

      if (has_attr(target, "datatype")) {
        std::string dt = trim_ws(get_attr_str(target, "datatype"));
        if (!dt.empty()) {
          jsoncons::json typed = jsoncons::json::object();
          typed.insert_or_assign("@value", std::move(raw));
          typed.insert_or_assign("@type", expand_rdfa_term(dt, vocab, prefixes));
          return typed;
        }
      }
      return jsoncons::json(std::move(raw));
    };

    if (has_typeof || (has_about && !current_subj)) {
      jsoncons::json new_node = jsoncons::json::object();
      std::string id;
      if (has_about) {
        id = maybe_resolve_url(trim_ws(get_attr_str(el, "about")),
                                resolve_urls_, base_url_);
      } else if (has_resource) {
        id = maybe_resolve_url(trim_ws(get_attr_str(el, "resource")),
                                resolve_urls_, base_url_);
      } else {
        id = "_:b" + std::to_string(blank_counter++);
      }
      new_node.insert_or_assign("@id", std::move(id));

      if (has_typeof) {
        auto types = split_ws(get_attr_str(el, "typeof"));
        if (types.size() == 1) {
          new_node.insert_or_assign(
              "@type", expand_rdfa_term(types[0], vocab, prefixes));
        } else if (types.size() > 1) {
          jsoncons::json t_arr = jsoncons::json::array();
          for (const auto &t : types) {
            t_arr.push_back(expand_rdfa_term(t, vocab, prefixes));
          }
          new_node.insert_or_assign("@type", std::move(t_arr));
        }
      }

      for (lxq::NativeNodePtr c = lxq::dom::firstChild(el); c != nullptr;
           c = lxq::dom::nextSibling(c)) {
        if (is_element(c)) {
          self(self, c, vocab, prefixes, &new_node, depth + 1);
        }
      }

      if (has_prop && current_subj) {
        for (const auto &p : split_ws(get_attr_str(el, "property"))) {
          add_rdfa_prop(*current_subj, expand_rdfa_term(p, vocab, prefixes),
                        new_node);
        }
      } else {
        items.push_back(std::move(new_node));
      }
      return;
    }

    if (has_prop && current_subj) {
      jsoncons::json val = extract_literal_val(el);
      for (const auto &p : split_ws(get_attr_str(el, "property"))) {
        add_rdfa_prop(*current_subj, expand_rdfa_term(p, vocab, prefixes), val);
      }
    }

    if ((has_rel || has_rev) && current_subj) {
      std::string target_iri;
      if (has_resource) {
        target_iri = maybe_resolve_url(trim_ws(get_attr_str(el, "resource")),
                                        resolve_urls_, base_url_);
      } else if (has_attr(el, "href")) {
        target_iri = maybe_resolve_url(trim_ws(get_attr_str(el, "href")),
                                        resolve_urls_, base_url_);
      }
      if (!target_iri.empty()) {
        if (has_rel) {
          for (const auto &r : split_ws(get_attr_str(el, "rel"))) {
            add_rdfa_prop(*current_subj, expand_rdfa_term(r, vocab, prefixes),
                          jsoncons::json(target_iri));
          }
        }
        if (has_rev) {
          if (!current_subj->contains("@reverse") ||
              !(*current_subj)["@reverse"].is_object()) {
            current_subj->insert_or_assign("@reverse",
                                           jsoncons::json::object());
          }
          auto &rev_obj = (*current_subj)["@reverse"];
          for (const auto &r : split_ws(get_attr_str(el, "rev"))) {
            add_rdfa_prop(rev_obj, expand_rdfa_term(r, vocab, prefixes),
                          jsoncons::json(target_iri));
          }
        }
      }
    }

    for (lxq::NativeNodePtr c = lxq::dom::firstChild(el); c != nullptr;
         c = lxq::dom::nextSibling(c)) {
      if (is_element(c)) {
        self(self, c, vocab, prefixes, current_subj, depth + 1);
      }
    }
  };

  walk_rdfa(walk_rdfa, node.getRaw(), "", default_rdfa_prefixes(), nullptr, 0);

  if (absl::EqualsIgnoreCase(format_, "common")) {
    jsoncons::json common_items = jsoncons::json::array();
    for (const auto &it : items.array_range()) {
      common_items.push_back(rdfa_node_to_common(it));
    }
    items = std::move(common_items);
  }

  store_step_json(key_, std::move(items), opts_, values, dict);
}

} // namespace scraper
