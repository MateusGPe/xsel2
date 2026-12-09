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

namespace {

using namespace xml_helpers;
using xml_helpers::add_or_append_json;
using xml_helpers::push_element_children_reverse;
using xml_helpers::split_ws_tokens;
using xsel::common::trim_ws;

bool has_class_token_exact(lxq::NativeNodePtr el, std::string_view token) {
  const std::string cls_attr = get_attr_str(el, "class");
  for (std::string_view cls : split_ws_tokens(cls_attr)) {
    if (cls == token) {
      return true;
    }
  }
  return false;
}

std::string url_decode_kev(std::string_view in) {
  return xsel::common::percent_decode(in, true);
}

void push_kev_value(jsoncons::json &obj, std::string_view key,
                    std::string val, bool force_array = false) {
  add_or_append_json(obj, key, jsoncons::json(std::move(val)), force_array);
}

jsoncons::json parse_coins_spec(std::string_view title) {
  jsoncons::json ctx = jsoncons::json::object();
  jsoncons::json rft = jsoncons::json::object();

  size_t pos = 0;
  while (pos <= title.size()) {
    size_t amp = title.find('&', pos);
    std::string_view pair =
        amp == std::string_view::npos ? title.substr(pos)
                                      : title.substr(pos, amp - pos);
    if (!pair.empty()) {
      size_t eq = pair.find('=');
      std::string key = url_decode_kev(eq == std::string_view::npos
                                           ? pair
                                           : pair.substr(0, eq));
      std::string val = url_decode_kev(eq == std::string_view::npos
                                           ? std::string_view{}
                                           : pair.substr(eq + 1));
      if (!key.empty()) {
        if (absl::StartsWith(key, "rft.")) {
          std::string sub = key.substr(4);
          if (!sub.empty()) {
            push_kev_value(rft, sub, std::move(val), /*force_array=*/(sub == "au"));
          }
        } else if (key == "rft_id") {
          push_kev_value(ctx, key, std::move(val), /*force_array=*/true);
        } else {
          push_kev_value(ctx, key, std::move(val));
        }
      }
    }
    if (amp == std::string_view::npos) {
      break;
    }
    pos = amp + 1;
  }

  if (!rft.empty()) {
    ctx.insert_or_assign("rft", std::move(rft));
  }
  return ctx;
}

std::string first_str(const jsoncons::json &obj, std::string_view key) {
  if (!obj.is_object() || !obj.contains(key)) {
    return {};
  }
  const auto &v = obj[key];
  if (v.is_string()) {
    return v.as_string();
  }
  if (v.is_array() && !v.empty() && v[0].is_string()) {
    return v[0].as_string();
  }
  return {};
}

jsoncons::json coins_spec_to_common(const jsoncons::json &spec) {
  jsoncons::json out = jsoncons::json::object();
  const jsoncons::json empty_obj = jsoncons::json::object();
  const auto &rft =
      (spec.contains("rft") && spec["rft"].is_object()) ? spec["rft"]
                                                        : empty_obj;

  std::string val_fmt = first_str(spec, "rft_val_fmt");
  std::string genre = first_str(rft, "genre");
  std::string type = genre;
  if (type.empty()) {
    if (absl::StrContains(val_fmt, "mtx:journal")) {
      type = "article";
    } else if (absl::StrContains(val_fmt, "mtx:book")) {
      type = "book";
    } else if (absl::StrContains(val_fmt, "mtx:dissertation")) {
      type = "dissertation";
    } else if (absl::StrContains(val_fmt, "mtx:patent")) {
      type = "patent";
    }
  }
  set_if_non_empty(out, "type", type);

  std::string title = first_str(rft, "atitle");
  if (title.empty()) {
    title = first_str(rft, "btitle");
  }
  if (title.empty()) {
    title = first_str(rft, "title");
  }
  set_if_non_empty(out, "title", title);

  std::string container = first_str(rft, "jtitle");
  if (container.empty()) {
    container = first_str(rft, "stitle");
  }
  if (container.empty() && !first_str(rft, "atitle").empty()) {
    container = first_str(rft, "btitle");
  }
  set_if_non_empty(out, "container_title", container);

  jsoncons::json authors = jsoncons::json::array();
  if (rft.contains("au")) {
    const auto &au = rft["au"];
    if (au.is_array()) {
      for (const auto &a : au.array_range()) {
        if (a.is_string() && !a.as_string().empty()) {
          authors.push_back(a.as_string());
        }
      }
    } else if (au.is_string() && !au.as_string().empty()) {
      authors.push_back(au.as_string());
    }
  } else {
    std::string last = first_str(rft, "aulast");
    std::string first = first_str(rft, "aufirst");
    if (!last.empty() && !first.empty()) {
      authors.push_back(last + ", " + first);
    } else if (!last.empty()) {
      authors.push_back(last);
    }
  }
  if (!authors.empty()) {
    out.insert_or_assign("authors", std::move(authors));
  }

  set_if_non_empty(out, "date", first_str(rft, "date"));
  set_if_non_empty(out, "volume", first_str(rft, "volume"));
  set_if_non_empty(out, "issue", first_str(rft, "issue"));

  std::string spage = first_str(rft, "spage");
  std::string epage = first_str(rft, "epage");
  std::string pages = first_str(rft, "pages");
  if (pages.empty() && !spage.empty()) {
    pages = epage.empty() ? spage : (spage + "-" + epage);
  }
  set_if_non_empty(out, "pages", pages);

  set_if_non_empty(out, "issn", first_str(rft, "issn"));
  set_if_non_empty(out, "isbn", first_str(rft, "isbn"));

  if (spec.contains("rft_id") && spec["rft_id"].is_array()) {
    jsoncons::json ids = jsoncons::json::array();
    std::string doi;
    for (const auto &idv : spec["rft_id"].array_range()) {
      if (!idv.is_string()) {
        continue;
      }
      const std::string &s = idv.as_string();
      ids.push_back(s);
      if (doi.empty() && absl::StartsWith(s, "info:doi/")) {
        doi = s.substr(9);
      }
    }
    set_if_non_empty(out, "doi", doi);
    if (!ids.empty()) {
      out.insert_or_assign("identifiers", std::move(ids));
    }
  }

  return out;
}

} // namespace

void CoinsStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  if (!node.valid() || !node.getRaw()) {
    if (!key_.empty()) {
      values.clear();
    }
    return;
  }

  jsoncons::json result = jsoncons::json::array();
  std::vector<lxq::NativeNodePtr> stack{node.getRaw()};
  while (!stack.empty()) {
    lxq::NativeNodePtr cur = stack.back();
    stack.pop_back();
    if (is_element(cur) && tag_equals_ci(cur, "span") &&
        has_class_token_exact(cur, "Z3988") && has_attr(cur, "title")) {
      std::string title = trim_ws(get_attr_str(cur, "title"));
      if (!title.empty()) {
        jsoncons::json spec = parse_coins_spec(title);
        if (absl::EqualsIgnoreCase(format_, "common")) {
          result.push_back(coins_spec_to_common(spec));
        } else {
          result.push_back(std::move(spec));
        }
      }
    }
    push_element_children_reverse(cur, stack);
  }

  store_step_json(key_, std::move(result), opts_, values, dict);
}

} // namespace scraper
