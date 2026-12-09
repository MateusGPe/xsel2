#include "common/number_parse.hpp"
#include "scraper/steps/dom_steps.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/regex_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include "scraper/steps/xml_helpers.hpp"
#include <absl/container/flat_hash_set.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/str_join.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#ifdef LXQ_BACKEND_LIBXML2
#include <libxml/xmlversion.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#endif
#include <memory>
#include <sstream>
#include <stdexcept>

namespace scraper {

using xml_helpers::has_non_whitespace;
using xml_helpers::is_element;
using xsel::common::trim_ws;

void SubExtractStep::apply(Node node, std::vector<std::string> &values,
                           jsoncons::json &dict) {
  ExecutionContext local_ctx;
  apply(node, values, dict, local_ctx);
}

void SubExtractStep::apply(Node node, std::vector<std::string> &,
                           jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid() || !sub_extractor_) {
    return;
  }
  QueryResult sub_sel(node);
  ExtractionOptions opts;
  opts.inherit_from(ctx);
  opts.aborted = &ctx.abort_scraper;
  std::ostream &err_out = ctx.error_stream ? *ctx.error_stream : std::cerr;
  sub_extractor_->extract(sub_sel, dict, "each", err_out, opts);
}

std::shared_ptr<ConditionalStep>
ConditionalStep::make_exists(std::string_view sel, bool negate,
                             std::vector<std::shared_ptr<Step>> steps) {
  SelectorPtr parsed = SelectorParser::Create(std::string(sel));
  if (!parsed) {
    throw std::runtime_error(
        std::string(negate ? "unless_exists" : "when_exists") +
        ": failed to parse CSS selector: " + std::string(sel));
  }
  return std::shared_ptr<ConditionalStep>(
      new ConditionalStep(Kind::Exists, std::move(parsed), nullptr, negate,
                          std::move(steps)));
}

std::shared_ptr<ConditionalStep>
ConditionalStep::make_match(std::string_view pattern, bool negate,
                            const std::optional<std::string> &flags,
                            std::vector<std::shared_ptr<Step>> steps) {
  auto re = std::make_shared<re2::RE2>(std::string(pattern),
                                       detail::get_re2_options(flags));
  if (!re->ok()) {
    throw std::invalid_argument("when_match: invalid regex '" +
                                std::string(pattern) + "': " + re->error());
  }
  return std::shared_ptr<ConditionalStep>(
      new ConditionalStep(Kind::Match, nullptr, std::move(re), negate,
                          std::move(steps)));
}

void ConditionalStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict) {
  ExecutionContext local_ctx;
  apply(node, values, dict, local_ctx);
}

void ConditionalStep::apply(Node node, std::vector<std::string> &values,
                            jsoncons::json &dict, ExecutionContext &ctx) {
  bool ok = false;
  if (kind_ == Kind::Exists) {
    ctx.inc(&ExtractionMetrics::selector_attempts);
    const bool found =
        node.valid() &&
        detail::find_first_match(node.getRaw(), *selector_) != nullptr;
    if (!found) {
      ctx.inc(&ExtractionMetrics::selector_misses);
    }
    ok = negate_ ? !found : found;
  } else {
    bool matched = false;
    for (const auto &v : values) {
      if (re2::RE2::PartialMatch(v, *regex_)) {
        matched = true;
        break;
      }
    }
    ok = negate_ ? !matched : matched;
  }

  if (!ok) {
    return;
  }

  for (const auto &step : steps_) {
    if (!step) {
      continue;
    }
    step->apply(node, values, dict, ctx);
    if (ctx.skip_item || ctx.abort_scraper) {
      break;
    }
  }
}

std::shared_ptr<GuardStep>
GuardStep::make_skip_if_exists(std::string_view sel) {
  SelectorPtr parsed = SelectorParser::Create(std::string(sel));
  if (!parsed) {
    throw std::runtime_error(
        "skip_if_exists: failed to parse CSS selector: " + std::string(sel));
  }
  return std::shared_ptr<GuardStep>(
      new GuardStep(Mode::SkipIfExists, std::move(parsed), "", ""));
}

std::shared_ptr<GuardStep> GuardStep::make_skip_if_empty() {
  return std::shared_ptr<GuardStep>(
      new GuardStep(Mode::SkipIfEmpty, nullptr, "", ""));
}

std::shared_ptr<GuardStep>
GuardStep::make_abort_if_exists(std::string_view sel, std::string_view key,
                                std::string_view reason) {
  SelectorPtr parsed = SelectorParser::Create(std::string(sel));
  if (!parsed) {
    throw std::runtime_error(
        "abort_if_exists: failed to parse CSS selector: " + std::string(sel));
  }
  return std::shared_ptr<GuardStep>(
      new GuardStep(Mode::AbortIfExists, std::move(parsed), key, reason));
}

void GuardStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict) {
  ExecutionContext local_ctx;
  apply(node, values, dict, local_ctx);
}

void GuardStep::apply(Node node, std::vector<std::string> &values,
                      jsoncons::json &dict, ExecutionContext &ctx) {
  switch (mode_) {
  case Mode::SkipIfExists: {
    ctx.inc(&ExtractionMetrics::selector_attempts);
    const bool found =
        node.valid() &&
        detail::find_first_match(node.getRaw(), *selector_) != nullptr;
    if (!found) {
      ctx.inc(&ExtractionMetrics::selector_misses);
    } else {
      ctx.skip_item = true;
    }
    break;
  }
  case Mode::SkipIfEmpty:
    if (std::none_of(values.begin(), values.end(), has_non_whitespace)) {
      ctx.skip_item = true;
    }
    break;
  case Mode::AbortIfExists: {
    ctx.inc(&ExtractionMetrics::selector_attempts);
    const bool found =
        node.valid() &&
        detail::find_first_match(node.getRaw(), *selector_) != nullptr;
    if (!found) {
      ctx.inc(&ExtractionMetrics::selector_misses);
    } else {
      if (!key_.empty()) {
        jsoncons::json val = reason_.empty() ? jsoncons::json(true)
                                             : jsoncons::json(reason_);
        insert_into_json(dict, key_, std::move(val),
                         InsertOptions{InsertMode::Overwrite, false, true});
      }
      ctx.abort_scraper = true;
    }
    break;
  }
  }
}

namespace {

void apply_nav_node(Node target, std::string_view attr, bool own_text,
                    bool html, const std::shared_ptr<Extractor> &sub_extractor,
                    std::vector<std::string> &values, jsoncons::json &dict,
                    ExecutionContext &ctx) {
  if (!target.valid()) {
    return;
  }
  if (sub_extractor) {
    QueryResult sub_sel(target);
    ExtractionOptions opts;
    opts.inherit_from(ctx);
    opts.aborted = &ctx.abort_scraper;
    std::ostream &err_out = ctx.error_stream ? *ctx.error_stream : std::cerr;
    sub_extractor->extract(sub_sel, dict, "each", err_out, opts);
    return;
  }
  if (!attr.empty()) {
    if (auto a = target.Attribute(attr)) {
      values.push_back(*a);
    }
    return;
  }
  if (html) {
    values.push_back(lxq::dom::outerHtml(target.getRaw()));
    return;
  }
  if (own_text) {
    if (auto t = target.OwnText()) {
      values.push_back(trim_ws(*t));
    }
    return;
  }
  if (auto t = target.Text()) {
    values.push_back(trim_ws(*t));
  }
}

} // namespace

ClosestStep::ClosestStep(std::string_view selector, std::string_view attr,
                         bool own_text, bool html, bool include_self,
                         std::shared_ptr<Extractor> sub_extractor)
    : selector_(SelectorParser::Create(std::string(selector))), attr_(attr),
      own_text_(own_text), html_(html), include_self_(include_self),
      sub_extractor_(std::move(sub_extractor)) {
  if (!selector_) {
    throw std::invalid_argument(
        "closest: failed to parse CSS selector: " + std::string(selector));
  }
}

void ClosestStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void ClosestStep::apply(Node node, std::vector<std::string> &values,
                        jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  lxq::NativeNodePtr cur =
      include_self_ ? node.getRaw() : lxq::dom::parent(node.getRaw());
  while (cur != nullptr) {
    if (xml_helpers::is_element(cur) && selector_->matches(cur)) {
      apply_nav_node(Node(cur), attr_, own_text_, html_, sub_extractor_, values,
                     dict, ctx);
      return;
    }
    cur = lxq::dom::parent(cur);
  }
}

void ParentStep::apply(Node node, std::vector<std::string> &values,
                       jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void ParentStep::apply(Node node, std::vector<std::string> &values,
                       jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  lxq::NativeNodePtr p = lxq::dom::parent(node.getRaw());
  if (p != nullptr && xml_helpers::is_element(p)) {
    apply_nav_node(Node(p), attr_, own_text_, html_, sub_extractor_, values,
                   dict, ctx);
  }
}

SiblingsStep::SiblingsStep(std::string_view selector,
                           std::string_view direction, std::string_view attr,
                           bool own_text, bool html,
                           std::shared_ptr<Extractor> sub_extractor)
    : attr_(attr), own_text_(own_text), html_(html),
      sub_extractor_(std::move(sub_extractor)) {
  if (!selector.empty()) {
    selector_ = SelectorParser::Create(std::string(selector));
    if (!selector_) {
      throw std::invalid_argument(
          "siblings: failed to parse CSS selector: " + std::string(selector));
    }
  }
  if (direction == "all" || direction.empty()) {
    direction_ = Direction::All;
  } else if (direction == "next") {
    direction_ = Direction::Next;
  } else if (direction == "prev") {
    direction_ = Direction::Prev;
  } else {
    throw std::invalid_argument(
        "siblings: direction must be 'all', 'next', or 'prev'");
  }
}

void SiblingsStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict) {
  ExecutionContext empty_ctx;
  apply(node, values, dict, empty_ctx);
}

void SiblingsStep::apply(Node node, std::vector<std::string> &values,
                         jsoncons::json &dict, ExecutionContext &ctx) {
  if (!node.valid()) {
    return;
  }
  lxq::NativeNodePtr self_raw = node.getRaw();
  lxq::NativeNodePtr p = lxq::dom::parent(self_raw);
  if (p == nullptr) {
    return;
  }

  bool seen_self = false;
  for (lxq::NativeNodePtr cur = lxq::dom::firstChild(p); cur != nullptr;
       cur = lxq::dom::nextSibling(cur)) {
    if (cur == self_raw) {
      seen_self = true;
      continue;
    }
    if (!xml_helpers::is_element(cur)) {
      continue;
    }
    if (direction_ == Direction::Prev && seen_self) {
      break;
    }
    if (direction_ == Direction::Next && !seen_self) {
      continue;
    }
    if (selector_ && !selector_->matches(cur)) {
      continue;
    }
    apply_nav_node(Node(cur), attr_, own_text_, html_, sub_extractor_, values,
                   dict, ctx);
  }
}

} // namespace scraper
