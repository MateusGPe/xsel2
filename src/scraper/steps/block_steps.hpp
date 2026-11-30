#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scraper {

enum class BlockStatus {
  Ok,
  PrefixNotFound,
  NoOpeningDelimiter,
  UnbalancedBlock,
  ScanLimitExceeded
};

struct BlockExtractResult {
  std::string block;
  BlockStatus status = BlockStatus::PrefixNotFound;
  size_t bytes_scanned = 0;
};

namespace detail {
[[nodiscard]] BlockExtractResult
block_seeker_extract_with_status(std::string_view content,
                                 std::string_view prefix,
                                 size_t max_scan_bytes = 0);

[[nodiscard]] std::string block_seeker_extract(std::string_view content,
                                               std::string_view prefix);

[[nodiscard]] jsoncons::json parse_js_with_metrics(std::string_view source,
                                                   bool simplify, bool strict,
                                                   bool allow_empty,
                                                   ExecutionContext &ctx);
} // namespace detail

class BlockSeekerStep final : public Step {
public:
  explicit BlockSeekerStep(std::string_view prefix = "", bool strict = false)
      : prefix_str_(prefix), strict_(strict) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict, ExecutionContext &ctx) override;

private:
  std::string prefix_str_;
  bool strict_ = false;
};

class ParseStep final : public Step {
public:
  ParseStep(std::string_view objname, bool simplify = true,
            InsertOptions opts = {}, bool strict = false)
      : objname_(objname), simplify_(simplify), opts_(opts), strict_(strict) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict, ExecutionContext &ctx) override;

private:
  std::string objname_;
  bool simplify_;
  InsertOptions opts_;
  bool strict_ = false;
};

class BlockParserStep final : public Step {
public:
  struct AliasedTag {};

  explicit BlockParserStep(std::vector<std::string> prefixes,
                           bool strict = false)
      : strict_(strict) {
    entries_.reserve(prefixes.size());
    for (auto &p : prefixes) {
      std::string key = p;
      entries_.emplace_back(std::move(p), std::move(key));
    }
  }

  BlockParserStep(AliasedTag,
                  std::vector<std::pair<std::string, std::string>> entries,
                  bool strict = false)
      : entries_(std::move(entries)), strict_(strict) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict, ExecutionContext &ctx) override;

private:
  std::vector<std::pair<std::string, std::string>> entries_;
  bool strict_ = false;
};

} // namespace scraper
