#include "scraper/steps/regex_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include <absl/container/flat_hash_set.h>
#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace scraper {

namespace detail {

re2::RE2::Options get_re2_options(const std::optional<std::string> &flags_opt) {
  re2::RE2::Options opts;
  opts.set_log_errors(false);
  opts.set_case_sensitive(true);
  if (!flags_opt.has_value() || flags_opt->empty()) {
    return opts;
  }
  std::string rem = *flags_opt;
  bool icase = false;
  bool dotall = false;
  bool multiline = false;
  auto consume_word = [&](std::string_view word, bool &flag) {
    size_t pos = 0;
    while ((pos = rem.find(word, pos)) != std::string::npos) {
      flag = true;
      rem.erase(pos, word.size());
    }
  };
  consume_word("icase", icase);
  consume_word("dotall", dotall);
  consume_word("multiline", multiline);
  for (char c : rem) {
    if (c == 'i' || c == 'I') {
      icase = true;
    } else if (c == 's' || c == 'S') {
      dotall = true;
    } else if (c == 'm' || c == 'M') {
      multiline = true;
    }
  }
  opts.set_case_sensitive(!icase);
  if (dotall) {
    opts.set_dot_nl(true);
  }
  if (multiline) {
    opts.set_one_line(false);
  }
  return opts;
}

} // namespace detail

namespace {

void validate_regex(const re2::RE2 &regex, std::string_view context,
                    std::string_view pattern) {
  if (!regex.ok()) {
    throw std::invalid_argument(std::string(context) + ": invalid regex '" +
                                std::string(pattern) + "': " + regex.error());
  }
}

} // namespace

RegexReplaceStep::RegexReplaceStep(std::string_view pattern,
                                   std::string_view replacement,
                                   const std::optional<std::string> &flags)
    : pattern_str_(pattern),
      regex_(pattern_str_, detail::get_re2_options(flags)),
      replacement_str_(replacement) {
  validate_regex(regex_, "regex_replace", pattern_str_);
}

void RegexReplaceStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  for (auto &value : values) {
    re2::RE2::GlobalReplace(&value, regex_, replacement_str_);
  }
}

RegexFilterStep::RegexFilterStep(std::string_view pattern, bool negate,
                                 const std::optional<std::string> &flags)
    : pattern_str_(pattern),
      regex_(pattern_str_, detail::get_re2_options(flags)),
      negate_match_(negate) {
  validate_regex(regex_, "regex_filter", pattern_str_);
}

void RegexFilterStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  values.erase(std::remove_if(values.begin(), values.end(),
                              [this](const std::string &v) {
                                const bool is_match =
                                    re2::RE2::PartialMatch(v, regex_);
                                return negate_match_ ? is_match : !is_match;
                              }),
               values.end());
}

RegexExtractStep::RegexExtractStep(std::string_view pattern, int group_index,
                                   const std::optional<std::string> &flags)
    : pattern_str_(pattern),
      regex_(pattern_str_, detail::get_re2_options(flags)),
      group_index_(group_index) {
  validate_regex(regex_, "regex_extract", pattern_str_);
}

namespace {

void append_regex_groups(const re2::StringPiece *groups, size_t nsubmatch,
                         int group_index, bool skip_empty_in_multi,
                         std::vector<std::string> &out) {
  if (group_index <= 0) {
    size_t start_group = 0;
    if (group_index < 0) {
      start_group = static_cast<size_t>(-static_cast<int64_t>(group_index));
      if (start_group == 0) {
        start_group = 1;
      }
    }
    for (size_t i = start_group; i < nsubmatch; ++i) {
      if (groups[i].data() != nullptr &&
          (!skip_empty_in_multi || !groups[i].empty())) {
        out.emplace_back(groups[i].data(), groups[i].size());
      }
    }
  } else {
    const size_t idx = static_cast<size_t>(group_index);
    if (idx < nsubmatch && groups[idx].data() != nullptr) {
      out.emplace_back(groups[idx].data(), groups[idx].size());
    } else if (!skip_empty_in_multi || idx < nsubmatch) {
      out.emplace_back();
    }
  }
}

} // namespace

void RegexExtractStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  const int num_groups = regex_.NumberOfCapturingGroups();
  const int nsubmatch = num_groups + 1;
  std::vector<re2::StringPiece> match(static_cast<size_t>(nsubmatch));
  std::vector<std::string> new_values;
  new_values.reserve(values.size());

  for (const auto &value : values) {
    if (regex_.Match(value, 0, value.size(), re2::RE2::UNANCHORED, match.data(),
                     nsubmatch)) {
      append_regex_groups(match.data(), static_cast<size_t>(nsubmatch),
                          group_index_, false, new_values);
    } else if (group_index_ >= 0) {
      new_values.emplace_back("");
    }
  }
  values = std::move(new_values);
}

FilterStep::FilterStep(const std::vector<std::string> &patterns) {
  if (patterns.empty()) {
    throw std::runtime_error("filter: pattern list cannot be empty.");
  }
  for (const auto &p : patterns) {
    if (p.empty())
      continue;
    if (p[0] == '+') {
      if (p.size() > 1) {
        include_ac_.AddPattern(p.substr(1));
        has_include_ = true;
      }
    } else if (p[0] == '-') {
      if (p.size() > 1) {
        exclude_ac_.AddPattern(p.substr(1));
        has_exclude_ = true;
      }
    } else {
      include_ac_.AddPattern(p);
      has_include_ = true;
    }
  }
  if (has_include_)
    include_ac_.Compile();
  if (has_exclude_)
    exclude_ac_.Compile();
}

void FilterStep::apply(Node, std::vector<std::string> &values,
                       jsoncons::json &) {
  values.erase(std::remove_if(values.begin(), values.end(),
                              [this](const std::string &v) {
                                if (has_exclude_ &&
                                    exclude_ac_.HasAnyPattern(v)) {
                                  return true;
                                }
                                if (has_include_ &&
                                    !include_ac_.HasAnyPattern(v)) {
                                  return true;
                                }
                                return false;
                              }),
               values.end());
}

ReplaceManyStep::ReplaceManyStep(
    const absl::flat_hash_map<std::string, std::string> &mapping) {
  bool any_added = false;
  for (const auto &[from, to] : mapping) {
    if (from.empty()) {
      continue;
    }
    const uint32_t id = ac_.AddPattern(from);
    if (id != AhoCorasick::kInvalidPattern) {
      any_added = true;
      if (id >= replacements_.size()) {
        replacements_.resize(id + 1);
      }
      replacements_[id] = to;
    }
  }
  if (any_added) {
    ac_.Compile();
  }
}

void ReplaceManyStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  if (replacements_.empty()) {
    return;
  }
  AhoCorasick::MatchList matches;
  for (auto &v : values) {
    matches.clear();
    if (!ac_.Find(v, matches)) {
      continue;
    }
    std::sort(matches.begin(), matches.end(),
              [](const AhoCorasick::Match &a, const AhoCorasick::Match &b) {
                if (a.start != b.start) {
                  return a.start < b.start;
                }
                return a.length > b.length;
              });
    std::string out;
    out.reserve(v.size());
    size_t cursor = 0;
    for (const auto &m : matches) {
      if (m.start < cursor) {
        continue;
      }
      out.append(v, cursor, m.start - cursor);
      out.append(replacements_[m.pattern_id]);
      cursor = m.start + m.length;
    }
    out.append(v, cursor, v.size() - cursor);
    v = std::move(out);
  }
}

ExtractManyStep::ExtractManyStep(const std::vector<std::string> &patterns,
                                 bool unique)
    : unique_(unique) {
  for (const auto &p : patterns) {
    if (p.empty()) {
      continue;
    }
    const uint32_t id = ac_.AddPattern(p);
    if (id != AhoCorasick::kInvalidPattern) {
      if (id >= patterns_.size()) {
        patterns_.resize(id + 1);
      }
      patterns_[id] = p;
    }
  }
  ac_.Compile();
}

void ExtractManyStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &) {
  if (patterns_.empty()) {
    values.clear();
    return;
  }
  std::vector<std::string> extracted;
  absl::flat_hash_set<uint32_t> seen;
  AhoCorasick::MatchList matches;
  for (const auto &v : values) {
    matches.clear();
    if (!ac_.FindAny(v, matches)) {
      continue;
    }
    for (const auto &m : matches) {
      if (unique_ && !seen.insert(m.pattern_id).second) {
        continue;
      }
      extracted.push_back(patterns_[m.pattern_id]);
    }
  }
  values = std::move(extracted);
}

RegexFindAllStep::RegexFindAllStep(std::string_view pattern, int group_index,
                                   const std::optional<std::string> &flags)
    : pattern_str_(pattern),
      regex_(pattern_str_, detail::get_re2_options(flags)),
      group_index_(group_index) {
  validate_regex(regex_, "regex_find_all", pattern_str_);
}

void RegexFindAllStep::apply(Node, std::vector<std::string> &values,
                             jsoncons::json &) {
  const int num_groups = regex_.NumberOfCapturingGroups();
  std::vector<re2::StringPiece> groups(static_cast<size_t>(num_groups) + 1);
  std::vector<std::string> new_values;

  for (const auto &v : values) {
    const re2::StringPiece input(v);
    size_t pos = 0;
    while (pos <= input.size()) {
      if (!regex_.Match(input, pos, input.size(), re2::RE2::UNANCHORED,
                        groups.data(), num_groups + 1)) {
        break;
      }
      append_regex_groups(groups.data(), static_cast<size_t>(num_groups) + 1,
                          group_index_, true, new_values);

      const size_t match_start =
          static_cast<size_t>(groups[0].data() - input.data());
      const size_t match_end = match_start + groups[0].size();
      pos = (match_end > pos) ? match_end : (pos + 1);
    }
  }
  values = std::move(new_values);
}

RegexGroupsStep::RegexGroupsStep(std::string_view pattern,
                                 const std::optional<std::string> &flags,
                                 std::string_view prefix, InsertOptions opts)
    : pattern_str_(pattern),
      regex_(pattern_str_, detail::get_re2_options(flags)),
      prefix_(prefix),
      opts_(opts) {
  validate_regex(regex_, "regex_groups", pattern_str_);
}

void RegexGroupsStep::apply(Node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  const int num_groups = regex_.NumberOfCapturingGroups();
  const auto &named = regex_.NamedCapturingGroups();
  if (named.empty()) {
    values.clear();
    return;
  }
  std::vector<re2::StringPiece> groups(static_cast<size_t>(num_groups) + 1);
  for (const auto &v : values) {
    if (!regex_.Match(v, 0, v.size(), re2::RE2::UNANCHORED, groups.data(),
                      num_groups + 1)) {
      continue;
    }
    for (const auto &[name, idx] : named) {
      if (idx >= 1 && idx <= num_groups && groups[idx].data() != nullptr &&
          !groups[idx].empty()) {
        insert_into_json(
            dict, prefix_ + name,
            jsoncons::json(std::string(groups[idx].data(), groups[idx].size())),
            opts_);
      }
    }
  }
  values.clear();
}

RegexSplitStep::RegexSplitStep(std::string_view pattern, bool keep_empty,
                               const std::optional<std::string> &flags)
    : pattern_str_(pattern),
      regex_(pattern_str_, detail::get_re2_options(flags)),
      keep_empty_(keep_empty) {
  validate_regex(regex_, "regex_split", pattern_str_);
}

void RegexSplitStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &) {
  std::vector<std::string> result;
  for (const auto &v : values) {
    re2::StringPiece input(v);
    re2::StringPiece match;
    size_t last_end = 0;
    size_t search_pos = 0;
    while (search_pos <= input.size() &&
           regex_.Match(input, search_pos, input.size(), re2::RE2::UNANCHORED,
                        &match, 1)) {
      const size_t start = static_cast<size_t>(match.data() - input.data());
      const size_t end = start + match.size();
      if (match.empty()) {
        // Zero-width match: emit preceding slice without dropping bytes.
        if (start > last_end || keep_empty_) {
          std::string piece = v.substr(last_end, start - last_end);
          if (keep_empty_ || !piece.empty()) {
            result.push_back(std::move(piece));
          }
          last_end = start;
        }
        if (start >= v.size()) {
          break;
        }
        search_pos = start + 1;
      } else {
        std::string piece = v.substr(last_end, start - last_end);
        if (keep_empty_ || !piece.empty()) {
          result.push_back(std::move(piece));
        }
        last_end = end;
        search_pos = end;
      }
    }
    std::string tail = v.substr(last_end);
    if (keep_empty_ || !tail.empty()) {
      result.push_back(std::move(tail));
    }
  }
  values = std::move(result);
}

RegexCountStep::RegexCountStep(std::string_view pattern,
                               const std::optional<std::string> &flags,
                               std::string_view key)
    : pattern_str_(pattern),
      regex_(pattern_str_, detail::get_re2_options(flags)),
      key_(key) {
  validate_regex(regex_, "regex_count", pattern_str_);
}

void RegexCountStep::apply(Node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  size_t total = 0;
  for (auto &v : values) {
    size_t count = 0;
    re2::StringPiece input(v);
    re2::StringPiece match;
    size_t pos = 0;
    while (pos <= input.size() &&
           regex_.Match(input, pos, input.size(), re2::RE2::UNANCHORED, &match,
                        1)) {
      ++count;
      const size_t start = static_cast<size_t>(match.data() - input.data());
      pos = match.empty() ? (start + 1) : (start + match.size());
    }
    total += count;
    if (key_.empty()) {
      v = std::to_string(count);
    }
  }
  if (!key_.empty()) {
    insert_into_json(dict, key_, jsoncons::json(static_cast<uint64_t>(total)),
                     InsertOptions{});
  }
}

FilterAllStep::FilterAllStep(const std::vector<std::string> &patterns)
    : empty_patterns_(patterns.empty()) {
  for (const auto &p : patterns) {
    if (!p.empty()) {
      ac_.AddPattern(p);
    }
  }
  if (!ac_.IsEmpty()) {
    ac_.Compile();
  }
}

void FilterAllStep::apply(Node, std::vector<std::string> &values,
                          jsoncons::json &) {
  if (empty_patterns_ || ac_.IsEmpty()) {
    return;
  }
  std::vector<std::string> kept;
  kept.reserve(values.size());
  for (auto &v : values) {
    if (ac_.HasAllPatterns(v)) {
      kept.push_back(std::move(v));
    }
  }
  values = std::move(kept);
}

} // namespace scraper
