#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <cstddef>
#include <string>
#include <string_view>

namespace scraper {

class DlStep final : public Step {
public:
  DlStep(std::string_view key = "", bool normalize_keys = false,
         bool trim_values = true, bool collapse_single = true,
         InsertOptions opts = {})
      : key_(key), normalize_keys_(normalize_keys), trim_values_(trim_values),
        collapse_single_(collapse_single), opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  bool normalize_keys_;
  bool trim_values_;
  bool collapse_single_;
  InsertOptions opts_;
};

class FormsStep final : public Step {
public:
  FormsStep(std::string_view key = "", bool include_hidden = true,
            bool include_options = true, std::string_view base_url = "",
            InsertOptions opts = {})
      : key_(key), include_hidden_(include_hidden),
        include_options_(include_options), base_url_(base_url), opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  bool include_hidden_;
  bool include_options_;
  std::string base_url_;
  InsertOptions opts_;
};

class MicrodataStep final : public Step {
public:
  MicrodataStep(std::string_view key = "", bool resolve_urls = false,
                std::string_view base_url = "", InsertOptions opts = {},
                std::string_view format = "raw")
      : key_(key), resolve_urls_(resolve_urls), base_url_(base_url),
        opts_(opts), format_(format.empty() ? "raw" : format) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  bool resolve_urls_;
  std::string base_url_;
  InsertOptions opts_;
  std::string format_;
};

class ExtractLinksStep final : public Step {
public:
  ExtractLinksStep(std::string_view key = "", std::string_view base_url = "",
                   bool unique = true, bool include_rel_links = true,
                   InsertOptions opts = {}, std::string_view format = "raw")
      : key_(key), base_url_(base_url), unique_(unique),
        include_rel_links_(include_rel_links), opts_(opts),
        format_(format.empty() ? "raw" : format) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  std::string base_url_;
  bool unique_;
  bool include_rel_links_;
  InsertOptions opts_;
  std::string format_;
};

class ExtractMediaStep final : public Step {
public:
  ExtractMediaStep(std::string_view key = "", std::string_view base_url = "",
                   bool parse_srcset = true, InsertOptions opts = {})
      : key_(key), base_url_(base_url), parse_srcset_(parse_srcset),
        opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  std::string base_url_;
  bool parse_srcset_;
  InsertOptions opts_;
};

class ReadabilityStep final : public Step {
public:
  ReadabilityStep(std::string_view key = "", bool include_html = false,
                  bool include_headings = true, size_t min_text_len = 25,
                  InsertOptions opts = {})
      : key_(key), include_html_(include_html),
        include_headings_(include_headings), min_text_len_(min_text_len),
        opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  bool include_html_;
  bool include_headings_;
  size_t min_text_len_;
  InsertOptions opts_;
};

/// Extracts visible text from the current node subtree, ignoring comments,
/// hidden elements (`hidden`, `display:none`, `visibility:hidden`, `opacity:0`,
/// `font-size:0`), handling `direction:rtl` + `unicode-bidi:bidi-override`,
/// flex `order`, and simple `<style>` `::before`/`::after` `content: attr(...)`.
class VisibleTextStep final : public Step {
public:
  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;
};

class ListsStep final : public Step {
public:
  ListsStep(std::string_view key = "", bool nested = true,
            InsertOptions opts = {})
      : key_(key), nested_(nested), opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  bool nested_;
  InsertOptions opts_;
};

class HeadingsStep final : public Step {
public:
  HeadingsStep(std::string_view key = "", int min_level = 1, int max_level = 6,
               InsertOptions opts = {})
      : key_(key), min_level_(min_level), max_level_(max_level), opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  int min_level_;
  int max_level_;
  InsertOptions opts_;
};

} // namespace scraper
