#pragma once

#include "scraper/extractor.hpp"
#include "scraper/steps/block_steps.hpp"
#include "scraper/steps/dict_steps.hpp"
#include "scraper/steps/dom_steps.hpp"
#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
#include "scraper/steps/eidos_steps.hpp"
#endif
#include "scraper/steps/extraction_steps.hpp"
#include "scraper/steps/json_steps.hpp"
#include "scraper/steps/js_steps.hpp"
#include "scraper/steps/metadata_steps.hpp"
#include "scraper/steps/regex_steps.hpp"
#include "scraper/steps/text_steps.hpp"
#include "scraper/steps/type_steps.hpp"
#include "scraper/steps/url_steps.hpp"
#include <absl/container/flat_hash_map.h>
#include <concepts>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scraper {

class Scraper {
public:
  Scraper() = default;
  Scraper(const Scraper &other);
  Scraper &operator=(const Scraper &other);
  Scraper(Scraper &&) noexcept = default;
  Scraper &operator=(Scraper &&) noexcept = default;
  virtual ~Scraper() = default;

  void scrape_document(Document &document, jsoncons::json &data,
                       std::string_view error_prefix,
                       std::ostream &error_stream = std::cerr);

  void scrape_document(Document &document, jsoncons::json &data,
                       std::string_view error_prefix,
                       std::ostream &error_stream,
                       const ExtractionOptions &opts);

  void perform_extraction(QueryResult &selection, jsoncons::json &data,
                          std::string_view error_prefix,
                          std::ostream &error_stream = std::cerr);

  void perform_extraction(QueryResult &selection, jsoncons::json &data,
                          std::string_view error_prefix,
                          std::ostream &error_stream,
                          const ExtractionOptions &opts);

  [[nodiscard]] jsoncons::json scrape_from_string(std::string_view content);
  [[nodiscard]] jsoncons::json scrape_from_file(std::string_view filename);

  void set_error_policy(ErrorPolicy policy) noexcept { error_policy_ = policy; }
  [[nodiscard]] ErrorPolicy error_policy() const noexcept {
    return error_policy_;
  }
  [[nodiscard]] const std::vector<std::string> &errors() const noexcept {
    return errors_;
  }
  void clear_errors() noexcept { errors_.clear(); }

  [[nodiscard]] const ExtractionMetrics &metrics() const noexcept {
    return last_metrics_;
  }
  void reset_metrics() noexcept { last_metrics_.reset(); }

  void set_strict_js(bool strict) noexcept { strict_js_ = strict; }
  [[nodiscard]] bool strict_js() const noexcept { return strict_js_; }

  void set_strict_eidos(bool strict) noexcept { strict_eidos_ = strict; }
  [[nodiscard]] bool strict_eidos() const noexcept { return strict_eidos_; }

  void add_eidos_context_file(std::string path) {
    eidos_context_files_.push_back(std::move(path));
  }
  [[nodiscard]] const std::vector<std::string> &
  eidos_context_files() const noexcept {
    return eidos_context_files_;
  }

  void set_max_scan_bytes(size_t max_bytes) noexcept {
    max_scan_bytes_ = max_bytes;
  }
  [[nodiscard]] size_t max_scan_bytes() const noexcept {
    return max_scan_bytes_;
  }

  void set_max_digger_tokens(size_t max_tokens) noexcept {
    max_digger_tokens_ = max_tokens;
  }
  [[nodiscard]] size_t max_digger_tokens() const noexcept {
    return max_digger_tokens_;
  }

  void set_js_memory_limit(size_t bytes) noexcept {
    js_config_.limits.memory_limit_bytes = bytes;
  }
  [[nodiscard]] size_t js_memory_limit() const noexcept {
    return js_config_.limits.memory_limit_bytes;
  }

  void set_js_max_stack(size_t bytes) noexcept {
    js_config_.limits.max_stack_bytes = bytes;
  }
  [[nodiscard]] size_t js_max_stack() const noexcept {
    return js_config_.limits.max_stack_bytes;
  }

  void set_js_timeout_ms(size_t ms) noexcept {
    js_config_.limits.timeout_ms = ms;
  }
  [[nodiscard]] size_t js_timeout_ms() const noexcept {
    return js_config_.limits.timeout_ms;
  }

  void set_js_url(std::string url) { js_config_.url = std::move(url); }
  [[nodiscard]] const std::string &js_url() const noexcept {
    return js_config_.url;
  }

  void set_js_browser_shims(bool enabled) noexcept {
    js_config_.enable_browser_shims = enabled;
  }
  [[nodiscard]] bool js_browser_shims() const noexcept {
    return js_config_.enable_browser_shims;
  }

  void set_js_shim_config(js::JsShimConfig cfg) {
    js_config_.shims = std::move(cfg);
  }
  [[nodiscard]] const js::JsShimConfig &js_shim_config() const noexcept {
    return js_config_.shims;
  }

  [[nodiscard]] const js::JsConfig &js_config() const noexcept {
    return js_config_;
  }

  void set_js_debug(const js::JsDebugConfig &cfg) noexcept {
    js_config_.debug = cfg;
  }
  [[nodiscard]] const js::JsDebugConfig &js_debug() const noexcept {
    return js_config_.debug;
  }
  void set_js_trace_sink(std::shared_ptr<js::JsTraceSink> sink) noexcept {
    js_config_.trace_sink = std::move(sink);
  }

  void apply_js_mock(js::JsMockSpec spec) {
    js_mocks_.push_back(std::move(spec));
  }
  void js_mock_value(std::string_view path, const jsoncons::json &value) {
    apply_js_mock(js::MockValueSpec{std::string(path), value});
  }
  void js_mock_fn(std::string_view path, std::string_view js_code) {
    apply_js_mock(js::MockFnSpec{std::string(path), std::string(js_code)});
  }
  void js_mock_fetch(std::string_view pattern, int status,
                     std::string_view body,
                     const jsoncons::json &headers = jsoncons::json::object()) {
    apply_js_mock(js::MockFetchSpec{std::string(pattern), status,
                                    std::string(body), headers});
  }
  void add_js_spy(std::string_view path) { js_spies_.emplace_back(path); }

  [[nodiscard]] const js::JsDebugReport &js_debug_report() const noexcept {
    return last_js_debug_report_;
  }

  [[nodiscard]] const js::JsShimState &js_shim_state() const noexcept {
    return last_js_shim_state_;
  }

  [[nodiscard]] const std::vector<std::shared_ptr<Extractor>> &
  get_extractors() const noexcept {
    return extractors_;
  }

  void set_extractors(std::vector<std::shared_ptr<Extractor>> extractors) {
    extractors_ = std::move(extractors);
  }

  [[nodiscard]] const std::vector<std::shared_ptr<Step>> &
  get_finalize_steps() const noexcept {
    return finalize_steps_;
  }

  void set_finalize_steps(std::vector<std::shared_ptr<Step>> steps) {
    finalize_steps_ = std::move(steps);
  }

  [[nodiscard]] const std::vector<js::JsMockSpec> &
  get_js_mocks() const noexcept {
    return js_mocks_;
  }

  [[nodiscard]] const std::vector<std::string> &
  get_js_spies() const noexcept {
    return js_spies_;
  }

  void set_in_block(bool v) noexcept { in_block_ = v; }
  [[nodiscard]] bool in_block() const noexcept { return in_block_; }

protected:
  void add_step(std::shared_ptr<Step> step);
  void add_dict_step(std::shared_ptr<Step> step);
  std::vector<std::shared_ptr<Extractor>> extractors_;
  std::vector<std::shared_ptr<Step>> finalize_steps_;
  ErrorPolicy error_policy_ = ErrorPolicy::LogAndContinue;
  std::vector<std::string> errors_;
  bool in_block_ = false;
  ExtractionMetrics last_metrics_;
  bool strict_js_ = false;
  bool strict_eidos_ = false;
  std::vector<std::string> eidos_context_files_;
#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
  std::shared_ptr<EidosModelCache> eidos_model_cache_ =
      std::make_shared<EidosModelCache>();
#endif
  size_t max_scan_bytes_ = 0;
  size_t max_digger_tokens_ = 0;
  js::JsConfig js_config_;
  std::vector<js::JsMockSpec> js_mocks_;
  std::vector<std::string> js_spies_;
  js::JsDebugReport last_js_debug_report_;
  js::JsShimState last_js_shim_state_;
};

template <typename Derived> class ScraperBuilderBase : public Scraper {
public:
  Derived &Select(std::string_view selector, std::string_view key = "") {
    SelectorPtr sel_ptr =
        parse_selector_or_throw(selector, "Failed to parse CSS selector: ");
    extractors_.push_back(std::make_shared<Extractor>(std::move(sel_ptr), key));
    return self();
  }

  Derived &Trim() {
    add_step(std::make_shared<TrimStep>());
    return self();
  }

  Derived &Squish() {
    add_step(std::make_shared<StripStep>());
    return self();
  }

  Derived &Lower() {
    add_step(std::make_shared<LowerStep>());
    return self();
  }

  Derived &Upper() {
    add_step(std::make_shared<UpperStep>());
    return self();
  }

  Derived &Unescape(bool url_decode = true) {
    add_step(std::make_shared<UnescapeStep>(url_decode));
    return self();
  }

  Derived &Replace(std::string_view from, std::string_view to = "",
                   bool first_only = false) {
    add_step(std::make_shared<ReplaceStep>(from, to, first_only));
    return self();
  }

  Derived &
  Replace(const absl::flat_hash_map<std::string, std::string> &mapping) {
    add_step(std::make_shared<ReplaceManyStep>(mapping));
    return self();
  }

  Derived &Split(std::string_view delimiter, bool keep_empty_parts = false) {
    add_step(std::make_shared<SplitStep>(delimiter, keep_empty_parts));
    return self();
  }

  Derived &Join(std::string_view delimiter) {
    add_step(std::make_shared<JoinStep>(delimiter));
    return self();
  }

  Derived &Prepend(std::string_view prefix) {
    add_step(std::make_shared<PrependStep>(prefix));
    return self();
  }

  Derived &Append(std::string_view suffix) {
    add_step(std::make_shared<AppendStep>(suffix));
    return self();
  }

  Derived &DropEmpty(bool also_trim = true) {
    add_step(std::make_shared<RemoveEmptyStep>(also_trim));
    return self();
  }

  Derived &Substring(int start_pos,
                     std::optional<int> length = std::nullopt) {
    add_step(std::make_shared<SubstringStep>(start_pos, length));
    return self();
  }

  Derived &StripComments(bool multiline = true, bool single_line = true) {
    add_step(std::make_shared<StripCommentsStep>(multiline, single_line));
    return self();
  }

  Derived &RegexReplace(std::string_view pattern, std::string_view replacement,
                        const std::optional<std::string> &flags = std::nullopt) {
    add_step(std::make_shared<RegexReplaceStep>(pattern, replacement, flags));
    return self();
  }

  Derived &RegexFilter(std::string_view pattern, bool negate = false,
                       const std::optional<std::string> &flags = std::nullopt) {
    add_step(std::make_shared<RegexFilterStep>(pattern, negate, flags));
    return self();
  }

  Derived &RegexExtract(std::string_view pattern, int group_index = 0,
                        const std::optional<std::string> &flags = std::nullopt) {
    add_step(std::make_shared<RegexExtractStep>(pattern, group_index, flags));
    return self();
  }

  Derived &
  RegexFindAll(std::string_view pattern, int group_index = 0,
               const std::optional<std::string> &flags = std::nullopt) {
    add_step(std::make_shared<RegexFindAllStep>(pattern, group_index, flags));
    return self();
  }

  Derived &
  RegexGroups(std::string_view pattern,
              const std::optional<std::string> &flags = std::nullopt,
              std::string_view prefix = "", InsertOptions opts = {}) {
    add_step(std::make_shared<RegexGroupsStep>(pattern, flags, prefix, opts));
    return self();
  }

  Derived &Filter(const std::vector<std::string> &patterns) {
    add_step(std::make_shared<FilterStep>(patterns));
    return self();
  }

  Derived &FilterAll(const std::vector<std::string> &patterns) {
    add_step(std::make_shared<FilterAllStep>(patterns));
    return self();
  }

  Derived &RegexSplit(std::string_view pattern, bool keep_empty = false,
                      const std::optional<std::string> &flags = std::nullopt) {
    add_step(std::make_shared<RegexSplitStep>(pattern, keep_empty, flags));
    return self();
  }

  Derived &RegexCount(std::string_view pattern,
                      const std::optional<std::string> &flags = std::nullopt,
                      std::string_view key = "") {
    add_step(std::make_shared<RegexCountStep>(pattern, flags, key));
    return self();
  }

  Derived &Find(std::string_view sel,
                QueryAllStep::Type type = QueryAllStep::Type::Text,
                std::vector<std::string> attrs = {}, bool squish = true,
                bool required = false) {
    add_step(std::make_shared<FindFirstStep>(sel, type, std::move(attrs),
                                             squish, required));
    return self();
  }

  template <std::convertible_to<std::string_view> AttrStr>
  Derived &Find(std::string_view sel, QueryAllStep::Type type, AttrStr &&attr,
                bool squish = true, bool required = false) {
    add_step(std::make_shared<FindFirstStep>(
        sel, type, std::forward<AttrStr>(attr), squish, required));
    return self();
  }

  Derived &FindAll(std::string_view sel,
                   QueryAllStep::Type type = QueryAllStep::Type::Text,
                   std::vector<std::string> attrs = {}, bool squish = false,
                   bool required = false) {
    add_step(std::make_shared<QueryAllStep>(sel, type, std::move(attrs), squish,
                                            required));
    return self();
  }

  template <std::convertible_to<std::string_view> AttrStr>
  Derived &FindAll(std::string_view sel, QueryAllStep::Type type,
                   AttrStr &&attr, bool squish = false, bool required = false) {
    add_step(std::make_shared<QueryAllStep>(
        sel, type, std::forward<AttrStr>(attr), squish, required));
    return self();
  }

  Derived &ExtractFields(std::vector<FieldSpec> specs,
                         InsertOptions opts = {}) {
    add_step(std::make_shared<ExtractFieldsStep>(std::move(specs), opts));
    return self();
  }

  Derived &Text(bool own_text = false) {
    add_step(std::make_shared<TextStep>(own_text));
    return self();
  }

  Derived &Attr(std::string_view attr_name) {
    add_step(std::make_shared<AttrStep>(attr_name));
    return self();
  }

  Derived &AttrFallback(std::vector<std::string> attr_names) {
    add_step(std::make_shared<AttrStep>(std::move(attr_names)));
    return self();
  }

  Derived &Set(std::string_view name, InsertOptions opts = {},
               ValueType type = ValueType::String) {
    add_step(std::make_shared<SetStep>(name, opts, type));
    return self();
  }

  Derived &AppendTo(std::string_view key, bool allow_empty = false) {
    add_step(std::make_shared<AppendToStep>(key, allow_empty));
    return self();
  }

  Derived &Count(std::string_view dict_key, InsertOptions opts = {}) {
    add_step(std::make_shared<CountValuesStep>(dict_key, opts));
    return self();
  }

  Derived &First(size_t count = 1) {
    add_step(std::make_shared<SliceSelectionStep>(
        SliceSelectionStep::Mode::First, count));
    return self();
  }

  Derived &Last(size_t count = 1) {
    add_step(std::make_shared<SliceSelectionStep>(
        SliceSelectionStep::Mode::Last, count));
    return self();
  }

  Derived &Nth(size_t index) {
    add_step(std::make_shared<SliceSelectionStep>(
        SliceSelectionStep::Mode::Nth, index));
    return self();
  }

  Derived &Slice(size_t start_idx, size_t end_idx_inclusive) {
    add_step(std::make_shared<SliceSelectionStep>(
        SliceSelectionStep::Mode::Range, start_idx, end_idx_inclusive));
    return self();
  }

  Derived &Unique(bool preserve_order = true) {
    add_step(std::make_shared<UniqueStep>(preserve_order));
    return self();
  }

  Derived &Default(std::string_view default_value) {
    add_step(std::make_shared<DefaultIfEmptyStep>(default_value));
    return self();
  }

  Derived &Debug(std::string_view prefix = "DEBUG: ", bool print_dict = false,
                 bool print_node = false, std::ostream &out = std::cerr) {
    add_step(std::make_shared<DebugPrintStep>(prefix, print_dict, print_node,
                                              out));
    return self();
  }

  Derived &JsBlock(std::string_view prefix = "", bool strict = false) {
    add_step(std::make_shared<BlockSeekerStep>(prefix, strict));
    return self();
  }

  Derived &JsBlocks(std::vector<std::string> prefixes, bool strict = false) {
    add_step(std::make_shared<BlockParserStep>(std::move(prefixes), strict));
    return self();
  }

  Derived &
  JsBlocksAliased(std::vector<std::pair<std::string, std::string>> entries,
                  bool strict = false) {
    add_step(std::make_shared<BlockParserStep>(BlockParserStep::AliasedTag{},
                                               std::move(entries), strict));
    return self();
  }

  Derived &ParseJs(std::string_view objname, bool simplify = true,
                   InsertOptions opts = {}, bool strict = false) {
    add_step(std::make_shared<ParseStep>(objname, simplify, opts, strict));
    return self();
  }

  Derived &Flatten() {
    add_dict_step(std::make_shared<FlattenDictStep>());
    return self();
  }

  Derived &PickKeys(const std::vector<std::string> &keys_to_keep) {
    add_dict_step(std::make_shared<FilterDictStep>(keys_to_keep));
    return self();
  }

  Derived &OmitKeys(const std::vector<std::string> &keys_to_remove) {
    add_dict_step(std::make_shared<RemoveKeysStep>(keys_to_remove));
    return self();
  }

  Derived &
  RenameKeys(absl::flat_hash_map<std::string, std::string> rename_map) {
    add_dict_step(std::make_shared<RenameKeysStep>(std::move(rename_map)));
    return self();
  }

  Derived &MergeKeys(std::vector<std::string> source_keys,
                     std::string target_key) {
    add_dict_step(std::make_shared<MergeKeysStep>(std::move(source_keys),
                                                  std::move(target_key)));
    return self();
  }

  Derived &SortArray(bool ascending = true) {
    add_dict_step(std::make_shared<SortArrayStep>(ascending));
    return self();
  }

  Derived &Deduplicate() {
    add_dict_step(std::make_shared<DeduplicateStep>());
    return self();
  }

  Derived &JmesPath(std::string_view expr) {
    add_dict_step(std::make_shared<JsonQueryStep>(
        xsel::query::QueryDialect::JmesPath, expr));
    return self();
  }

  Derived &JsonPath(std::string_view expr) {
    add_dict_step(std::make_shared<JsonQueryStep>(
        xsel::query::QueryDialect::JsonPath, expr));
    return self();
  }

  Derived &JsonParse(std::string_view objname = "",
                     xsel::query::JsonParseOptions opts = {},
                     bool strict = true, InsertOptions insert_opts = {},
                     bool lenient = false) {
    add_step(std::make_shared<JsonParseStep>(objname, opts, strict, insert_opts,
                                             lenient));
    return self();
  }

  Derived &JsonDump(bool pretty = false, int indent = 2,
                    std::string_view source_key = "") {
    add_step(std::make_shared<JsonDumpStep>(pretty, indent, source_key));
    return self();
  }

  Derived &CsvParse(std::string_view objname = "",
                    xsel::query::CsvOptions opts = {}, bool strict = true,
                    InsertOptions insert_opts = {}) {
    add_step(std::make_shared<CsvParseStep>(objname, opts, strict, insert_opts));
    return self();
  }

  Derived &CsvDump(xsel::query::CsvOptions opts = {},
                   std::string_view source_key = "") {
    add_step(std::make_shared<CsvDumpStep>(opts, source_key));
    return self();
  }

  Derived &JsonSchema(jsoncons::json schema, bool strict = true,
                      std::string_view error_key = "_schema_errors") {
    add_dict_step(std::make_shared<JsonSchemaStep>(std::move(schema), strict,
                                                   error_key));
    return self();
  }

  // ── Tier 1: Typed parsing, URLs, DOM gaps, Aho-Corasick, Hash/Base64 ──────

  Derived &ParseNumber(std::string_view decimal = ".",
                       std::string_view thousands = ",",
                       bool allow_float = true, std::string_view key = "",
                       InsertOptions opts = {}, bool compact = false,
                       bool si = false, bool si_loose = false) {
    add_step(std::make_shared<ParseNumberStep>(decimal, thousands, allow_float,
                                               key, opts, compact, si,
                                               si_loose));
    return self();
  }

  Derived &ParseDuration(std::string_view key = "",
                         std::string_view unit = "seconds",
                         InsertOptions opts = {}) {
    add_step(std::make_shared<ParseDurationStep>(key, unit, opts));
    return self();
  }

  Derived &ToInt(std::string_view key = "",
                 std::optional<jsoncons::json> default_val = std::nullopt,
                 InsertOptions opts = {}) {
    add_step(std::make_shared<CastValuesStep>(ValueType::Int, key,
                                              std::move(default_val), opts));
    return self();
  }

  Derived &ToFloat(std::string_view key = "",
                   std::optional<jsoncons::json> default_val = std::nullopt,
                   InsertOptions opts = {}) {
    add_step(std::make_shared<CastValuesStep>(ValueType::Float, key,
                                              std::move(default_val), opts));
    return self();
  }

  Derived &ToBool(std::string_view key = "",
                  std::optional<jsoncons::json> default_val = std::nullopt,
                  InsertOptions opts = {}) {
    add_step(std::make_shared<CastValuesStep>(ValueType::Bool, key,
                                              std::move(default_val), opts));
    return self();
  }

  Derived &CastKeys(absl::flat_hash_map<std::string, ValueType> schema) {
    add_dict_step(std::make_shared<CastKeysStep>(std::move(schema)));
    return self();
  }

  Derived &ResolveUrl(std::string_view base_url) {
    add_step(std::make_shared<ResolveUrlStep>(base_url));
    return self();
  }

  Derived &UrlPart(std::string_view part) {
    add_step(std::make_shared<UrlPartStep>(part));
    return self();
  }

  Derived &QueryParam(std::string_view name,
                      std::string_view default_val = "") {
    add_step(std::make_shared<QueryParamStep>(name, default_val));
    return self();
  }

  Derived &StripQuery(const std::vector<std::string> &keep_params = {},
                      const std::vector<std::string> &drop_params = {}) {
    add_step(std::make_shared<StripQueryStep>(keep_params, drop_params));
    return self();
  }

  Derived &FilterUrls(
      std::vector<std::string> allowed_domains = {},
      std::vector<std::string> blocked_domains = {},
      std::vector<std::string> allowed_schemes = {"http", "https"},
      std::string_view same_origin_of = "") {
    add_step(std::make_shared<FilterUrlsStep>(
        std::move(allowed_domains), std::move(blocked_domains),
        std::move(allowed_schemes), same_origin_of));
    return self();
  }

  Derived &Slugify(std::string_view separator = "-",
                   std::optional<size_t> max_len = std::nullopt) {
    add_step(std::make_shared<SlugifyStep>(separator, max_len));
    return self();
  }

  Derived &UrlDecode(bool plus_as_space = false) {
    add_step(std::make_shared<UrlDecodeStep>(plus_as_space));
    return self();
  }

  Derived &UrlEncode(bool space_as_plus = false) {
    add_step(std::make_shared<UrlEncodeStep>(space_as_plus));
    return self();
  }

  Derived &SetQueryParam(std::string_view name, std::string_view value) {
    add_step(std::make_shared<SetQueryParamStep>(name, value));
    return self();
  }

  Derived &MergeQueryParams(
      std::vector<std::pair<std::string, std::string>> params) {
    add_step(std::make_shared<MergeQueryParamsStep>(std::move(params)));
    return self();
  }

  Derived &NormalizeUrl(bool sort_query = true, bool strip_fragment = true,
                        bool strip_default_port = true) {
    add_step(std::make_shared<NormalizeUrlStep>(sort_query, strip_fragment,
                                                strip_default_port));
    return self();
  }

  Derived &Html(bool outer = false) {
    add_step(std::make_shared<HtmlStep>(outer));
    return self();
  }

  Derived &TagName() {
    add_step(std::make_shared<TagNameStep>());
    return self();
  }

  Derived &Classes() {
    add_step(std::make_shared<ClassesStep>());
    return self();
  }

  Derived &Attrs(bool data_only = false, InsertOptions opts = {}) {
    add_step(std::make_shared<AttrsStep>(data_only, opts));
    return self();
  }

  Derived &StripTags() {
    add_step(std::make_shared<StripTagsStep>());
    return self();
  }

  Derived &Base64Encode(bool urlsafe = false) {
    add_step(std::make_shared<Base64EncodeStep>(urlsafe));
    return self();
  }

  Derived &Base64Decode(bool urlsafe = false) {
    add_step(std::make_shared<Base64DecodeStep>(urlsafe));
    return self();
  }

  Derived &Hash(std::string_view algo = "fnv1a64") {
    add_step(std::make_shared<HashStep>(algo));
    return self();
  }

  Derived &ExtractMany(const std::vector<std::string> &patterns,
                       bool unique = true) {
    add_step(std::make_shared<ExtractManyStep>(patterns, unique));
    return self();
  }

  Derived &Sort(bool ascending = true, bool numeric = false) {
    add_step(std::make_shared<SortValuesStep>(ascending, numeric));
    return self();
  }

  Derived &Reverse() {
    add_step(std::make_shared<ReverseValuesStep>());
    return self();
  }

  Derived &ZipKeys(std::string_view keys_key, std::string_view values_key,
                   std::string_view target_key = "") {
    add_dict_step(
        std::make_shared<ZipKeysStep>(keys_key, values_key, target_key));
    return self();
  }

  Derived &XPath(std::string_view expr, std::string_view attr = "") {
    add_step(std::make_shared<XPathStep>(expr, attr));
    return self();
  }

#ifdef XSEL_USE_XPATH3
  Derived &XPath3(std::string_view expr, std::string_view attr = "") {
    add_step(std::make_shared<XPath3Step>(expr, attr));
    return self();
  }
#endif

  Derived &Table(std::string_view key = "", bool header = true,
                 bool normalize_headers = false, bool trim_cells = true,
                 InsertOptions opts = {}) {
    add_step(std::make_shared<TableStep>(key, header, normalize_headers,
                                         trim_cells, opts));
    return self();
  }

  Derived &Dl(std::string_view key = "", bool normalize_keys = false,
              bool trim_values = true, bool collapse_single = true,
              InsertOptions opts = {}) {
    add_step(std::make_shared<DlStep>(key, normalize_keys, trim_values,
                                      collapse_single, opts));
    return self();
  }

  Derived &Lists(std::string_view key = "", bool nested = true,
                 InsertOptions opts = {}) {
    add_step(std::make_shared<ListsStep>(key, nested, opts));
    return self();
  }

  Derived &Headings(std::string_view key = "", int min_level = 1,
                    int max_level = 6, InsertOptions opts = {}) {
    add_step(std::make_shared<HeadingsStep>(key, min_level, max_level, opts));
    return self();
  }

  Derived &Forms(std::string_view key = "", bool include_hidden = true,
                 bool include_options = true, std::string_view base_url = "",
                 InsertOptions opts = {}) {
    add_step(std::make_shared<FormsStep>(key, include_hidden, include_options,
                                         base_url, opts));
    return self();
  }

  Derived &Microdata(std::string_view key = "", bool resolve_urls = false,
                     std::string_view base_url = "", InsertOptions opts = {},
                     std::string_view format = "raw") {
    add_step(std::make_shared<MicrodataStep>(key, resolve_urls, base_url, opts,
                                             format));
    return self();
  }

  Derived &ExtractLinks(std::string_view key = "",
                        std::string_view base_url = "", bool unique = true,
                        bool include_rel_links = true, InsertOptions opts = {},
                        std::string_view format = "raw") {
    add_step(std::make_shared<ExtractLinksStep>(
        key, base_url, unique, include_rel_links, opts, format));
    return self();
  }

  Derived &ExtractMedia(std::string_view key = "",
                        std::string_view base_url = "", bool parse_srcset = true,
                        InsertOptions opts = {}) {
    add_step(std::make_shared<ExtractMediaStep>(key, base_url, parse_srcset,
                                                opts));
    return self();
  }

  Derived &Readability(std::string_view key = "", bool include_html = false,
                       bool include_headings = true, size_t min_text_len = 25,
                       InsertOptions opts = {}) {
    add_step(std::make_shared<ReadabilityStep>(key, include_html,
                                               include_headings, min_text_len,
                                               opts));
    return self();
  }

#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
  Derived &EidosExtract(EidosExtractSpec spec, InsertOptions opts = {}) {
    add_step(std::make_shared<EidosExtractStep>(std::move(spec), opts));
    return self();
  }

  Derived &EidosFit(EidosFitSpec spec, InsertOptions opts = {}) {
    add_step(std::make_shared<EidosFitStep>(std::move(spec), opts));
    return self();
  }

  Derived &EidosDistill(EidosDistillSpec spec, InsertOptions opts = {}) {
    add_step(std::make_shared<EidosDistillStep>(std::move(spec), opts));
    return self();
  }

  Derived &EidosAuto(EidosAutoSpec spec, InsertOptions opts = {}) {
    add_step(std::make_shared<EidosAutoStep>(std::move(spec), opts));
    return self();
  }

  Derived &EidosInspect(EidosInspectSpec spec, InsertOptions opts = {}) {
    add_step(std::make_shared<EidosInspectStep>(std::move(spec), opts));
    return self();
  }
#endif

  Derived &ExtractMeta(std::string_view key = "meta",
                       bool include_json_ld = true, InsertOptions opts = {},
                       bool index_json_ld = false,
                       std::string_view format = "raw",
                       bool resolve_urls = false,
                       std::string_view base_url = "") {
    add_step(std::make_shared<ExtractMetaStep>(key, include_json_ld, opts,
                                               index_json_ld, format,
                                               resolve_urls, base_url));
    return self();
  }

  Derived &Rdfa(std::string_view key = "", bool resolve_urls = false,
                std::string_view base_url = "", InsertOptions opts = {},
                std::string_view format = "spec") {
    add_step(std::make_shared<RdfaStep>(key, resolve_urls, base_url, opts,
                                        format));
    return self();
  }

  Derived &Microformats(std::string_view key = "",
                        std::string_view base_url = "", InsertOptions opts = {},
                        std::string_view format = "spec") {
    add_step(std::make_shared<MicroformatsStep>(key, base_url, opts, format));
    return self();
  }

  Derived &Coins(std::string_view key = "", InsertOptions opts = {},
                 std::string_view format = "spec") {
    add_step(std::make_shared<CoinsStep>(key, opts, format));
    return self();
  }

  Derived &FormatMetadata(std::string_view profile = "common",
                          std::string_view source_key = "meta",
                          std::string_view target_key = "") {
    add_dict_step(
        std::make_shared<FormatMetadataStep>(profile, source_key, target_key));
    return self();
  }

  Derived &ParseDate(std::string_view fmt = "", std::string_view output = "iso",
                     std::string_view key = "", std::string_view tz = "UTC",
                     InsertOptions opts = {}, std::string_view now = "") {
    add_step(std::make_shared<ParseDateStep>(fmt, output, key, tz, opts, now));
    return self();
  }

  Derived &FormatDate(std::string_view fmt = "%Y-%m-%dT%H:%M:%SZ",
                      std::string_view tz = "UTC",
                      std::string_view input_fmt = "",
                      std::string_view key = "", InsertOptions opts = {}) {
    add_step(std::make_shared<FormatDateStep>(fmt, tz, input_fmt, key, opts));
    return self();
  }

  Derived &ParsePrice(std::string_view key = "", std::string_view prefix = "",
                      std::string_view default_currency = "",
                      InsertOptions opts = {}) {
    add_step(
        std::make_shared<ParsePriceStep>(key, prefix, default_currency, opts));
    return self();
  }

  Derived &ParseBytes(std::string_view unit = "bytes",
                      std::string_view key = "", InsertOptions opts = {}) {
    add_step(std::make_shared<ParseBytesStep>(unit, key, opts));
    return self();
  }

  Derived &UnicodeNormalize(std::string_view form = "NFC") {
    add_step(std::make_shared<UnicodeNormalizeStep>(form));
    return self();
  }

  Derived &StripAccents() {
    add_step(std::make_shared<StripAccentsStep>());
    return self();
  }

  Derived &FuzzyFilter(std::string_view query, double threshold = 0.8,
                       std::string_view algo = "jaro_winkler",
                       bool case_sensitive = false, bool sort_by_score = false) {
    add_step(std::make_shared<FuzzyFilterStep>(query, threshold, algo,
                                               case_sensitive, sort_by_score));
    return self();
  }

  Derived &Similarity(std::string_view query,
                      std::string_view algo = "jaro_winkler",
                      bool case_sensitive = false, std::string_view key = "") {
    add_step(std::make_shared<SimilarityStep>(query, algo, case_sensitive, key));
    return self();
  }

  Derived &MapValues(absl::flat_hash_map<std::string, std::string> mapping,
                     std::optional<std::string> default_val = std::nullopt) {
    add_step(std::make_shared<MapValuesStep>(std::move(mapping),
                                             std::move(default_val)));
    return self();
  }

  Derived &UnescapeHtml() {
    add_step(std::make_shared<UnescapeHtmlStep>());
    return self();
  }

  Derived &ParseSrcset(std::string_view mode = "largest") {
    add_step(std::make_shared<ParseSrcsetStep>(mode));
    return self();
  }

  Derived &CssUrl() {
    add_step(std::make_shared<CssUrlStep>());
    return self();
  }

  Derived &DecodeCfEmail() {
    add_step(std::make_shared<DecodeCfEmailStep>());
    return self();
  }

  Derived &Rot13() {
    add_step(std::make_shared<Rot13Step>());
    return self();
  }

  Derived &ReverseText() {
    add_step(std::make_shared<ReverseTextStep>());
    return self();
  }

  Derived &VisibleText() {
    add_step(std::make_shared<VisibleTextStep>());
    return self();
  }

  Derived &ParseDevalue(std::string_view objname = "", bool strict = true,
                        InsertOptions insert_opts = {}) {
    add_step(std::make_shared<ParseDevalueStep>(objname, strict, insert_opts));
    return self();
  }

  Derived &ParseRsc(std::string_view objname = "", bool strict = true,
                    InsertOptions insert_opts = {}) {
    add_step(std::make_shared<ParseRscStep>(objname, strict, insert_opts));
    return self();
  }

  Derived &ParseM3u8(std::string_view objname = "", bool strict = true,
                     InsertOptions insert_opts = {}) {
    add_step(std::make_shared<ParseM3u8Step>(objname, strict, insert_opts));
    return self();
  }

#ifdef XSEL_USE_AES
  Derived &DecryptAes128(std::string_view key, std::string_view iv = "",
                         std::string_view encoding = "raw", bool unpad = true) {
    add_step(std::make_shared<DecryptAes128Step>(key, iv, encoding, unpad));
    return self();
  }
#endif

  Derived &Truncate(size_t max_len, std::string_view suffix = "...") {
    add_step(std::make_shared<TruncateStep>(max_len, suffix));
    return self();
  }

  Derived &StripControlChars(bool keep_newlines = true) {
    add_step(std::make_shared<StripControlCharsStep>(keep_newlines));
    return self();
  }

  Derived &HexEncode() {
    add_step(std::make_shared<HexEncodeStep>());
    return self();
  }

  Derived &HexDecode(bool allow_0x_prefix = true) {
    add_step(std::make_shared<HexDecodeStep>(allow_0x_prefix));
    return self();
  }

  Derived &HmacSha256(std::string_view secret) {
    add_step(std::make_shared<HmacSha256Step>(secret));
    return self();
  }

#ifdef XSEL_USE_PHONE
  Derived &FormatPhone(std::string_view default_country = "US",
                       std::string_view style = "e164",
                       bool drop_invalid = true) {
    add_step(std::make_shared<FormatPhoneStep>(default_country, style,
                                               drop_invalid));
    return self();
  }

  Derived &ExtractPhones(std::string_view default_country = "US",
                         std::string_view style = "e164",
                         bool deduplicate = true) {
    add_step(std::make_shared<ExtractPhonesStep>(default_country, style,
                                                 deduplicate));
    return self();
  }
#endif

  Derived &Tee(std::vector<std::shared_ptr<Step>> steps) {
    add_step(std::make_shared<TeeStep>(std::move(steps)));
    return self();
  }

  Derived &Save(std::string_view name) {
    add_step(std::make_shared<SaveValuesStep>(name));
    return self();
  }

  Derived &Restore(std::string_view name) {
    add_step(std::make_shared<RestoreValuesStep>(name));
    return self();
  }

  Derived &CoalesceKeys(std::vector<CoalesceKeysStep::Rule> rules,
                        bool drop_sources = true) {
    add_dict_step(
        std::make_shared<CoalesceKeysStep>(std::move(rules), drop_sources));
    return self();
  }

  Derived &UnflattenKeys(std::string_view separator = ".") {
    add_dict_step(std::make_shared<UnflattenDictStep>(separator));
    return self();
  }

  Derived &JsonPointer(std::string_view pointer, std::string_view key = "") {
    add_dict_step(std::make_shared<JsonPointerStep>(pointer, key));
    return self();
  }

  Derived &JsonMergePatch(std::string_view patch_json) {
    add_dict_step(std::make_shared<JsonMergePatchStep>(patch_json));
    return self();
  }

  Derived &JsonPatch(std::string_view patch_json) {
    add_dict_step(std::make_shared<JsonPatchStep>(patch_json));
    return self();
  }

  Derived &GroupBy(std::string_view array_key, std::string_view by_key,
                   std::string_view out_key = "") {
    add_dict_step(std::make_shared<GroupByStep>(array_key, by_key, out_key));
    return self();
  }

  Derived &QueryParams(std::vector<QueryParamsStep::ParamMapping> param_to_key,
                       std::string_view default_val = "",
                       InsertOptions opts = {}) {
    add_step(std::make_shared<QueryParamsStep>(std::move(param_to_key),
                                               default_val, opts));
    return self();
  }

  Derived &AddStep(std::shared_ptr<Step> step) {
    add_step(std::move(step));
    return self();
  }

  Derived &Each(std::string_view selector, std::string_view key,
                std::vector<std::shared_ptr<Step>> steps) {
    SelectorPtr sel_ptr =
        parse_selector_or_throw(selector, "each: failed to parse CSS selector: ");
    auto ext = std::make_shared<Extractor>(std::move(sel_ptr), key);
    for (auto &step : steps) {
      ext->append_step(std::move(step));
    }
    add_step(std::make_shared<SubExtractStep>(std::move(ext)));
    return self();
  }

  Derived &Closest(std::string_view selector, std::string_view attr = "",
                   bool own_text = false, bool html = false,
                   bool include_self = true,
                   std::shared_ptr<Extractor> sub_extractor = nullptr) {
    add_step(std::make_shared<ClosestStep>(selector, attr, own_text, html,
                                           include_self,
                                           std::move(sub_extractor)));
    return self();
  }

  Derived &Parent(std::string_view attr = "", bool own_text = false,
                  bool html = false,
                  std::shared_ptr<Extractor> sub_extractor = nullptr) {
    add_step(std::make_shared<ParentStep>(attr, own_text, html,
                                          std::move(sub_extractor)));
    return self();
  }

  Derived &Siblings(std::string_view selector = "",
                    std::string_view direction = "all",
                    std::string_view attr = "", bool own_text = false,
                    bool html = false,
                    std::shared_ptr<Extractor> sub_extractor = nullptr) {
    add_step(std::make_shared<SiblingsStep>(selector, direction, attr, own_text,
                                            html, std::move(sub_extractor)));
    return self();
  }

  Derived &WhenExists(std::string_view selector,
                      std::vector<std::shared_ptr<Step>> steps,
                      bool negate = false) {
    add_step(ConditionalStep::make_exists(selector, negate, std::move(steps)));
    return self();
  }

  Derived &UnlessExists(std::string_view selector,
                        std::vector<std::shared_ptr<Step>> steps) {
    return WhenExists(selector, std::move(steps), true);
  }

  Derived &WhenMatch(std::string_view pattern,
                     std::vector<std::shared_ptr<Step>> steps,
                     bool negate = false,
                     const std::optional<std::string> &flags = std::nullopt) {
    add_step(ConditionalStep::make_match(pattern, negate, flags,
                                         std::move(steps)));
    return self();
  }

  Derived &SkipIfExists(std::string_view selector) {
    add_step(GuardStep::make_skip_if_exists(selector));
    return self();
  }

  Derived &SkipIfEmpty() {
    add_step(GuardStep::make_skip_if_empty());
    return self();
  }

  Derived &AbortIfExists(std::string_view selector, std::string_view key = "",
                         std::string_view reason = "") {
    add_step(GuardStep::make_abort_if_exists(selector, key, reason));
    return self();
  }

  Derived &Finalize(std::vector<std::shared_ptr<Step>> steps) {
    for (auto &step : steps) {
      if (step) {
        finalize_steps_.push_back(std::move(step));
      }
    }
    return self();
  }

  Derived &Include(const Scraper &other) {
    const auto &other_exts = other.get_extractors();
    const auto &other_fins = other.get_finalize_steps();
    const size_t ext_count = other_exts.size();
    const size_t fin_count = other_fins.size();
    extractors_.reserve(extractors_.size() + ext_count);
    for (size_t i = 0; i < ext_count; ++i) {
      if (other_exts[i]) {
        extractors_.push_back(std::make_shared<Extractor>(*other_exts[i]));
      }
    }
    finalize_steps_.reserve(finalize_steps_.size() + fin_count);
    for (size_t i = 0; i < fin_count; ++i) {
      if (other_fins[i]) {
        finalize_steps_.push_back(other_fins[i]);
      }
    }
    const auto &other_mocks = other.get_js_mocks();
    js_mocks_.insert(js_mocks_.end(), other_mocks.begin(), other_mocks.end());
    const auto &other_spies = other.get_js_spies();
    js_spies_.insert(js_spies_.end(), other_spies.begin(), other_spies.end());
    return self();
  }

  Derived &ExecScripts(std::string_view selector = "script",
                       bool ignore_errors = false) {
    add_step(std::make_shared<ExecScriptsStep>(selector, ignore_errors));
    return self();
  }

  Derived &EvalJs(std::string_view code, std::string_view key = "",
                  InsertOptions insert_opts = {}) {
    add_step(std::make_shared<EvalJsStep>(code, key, insert_opts));
    return self();
  }

  Derived &JsMock(js::JsMockSpec spec) {
    add_step(std::make_shared<JsMockStep>(std::move(spec)));
    return self();
  }

  Derived &JsMockValue(std::string_view path, const jsoncons::json &value) {
    return JsMock(js::MockValueSpec{std::string(path), value});
  }

  Derived &JsMockFn(std::string_view path, std::string_view js_code) {
    return JsMock(js::MockFnSpec{std::string(path), std::string(js_code)});
  }

  Derived &JsMockFetch(std::string_view pattern, int status,
                       std::string_view body,
                       const jsoncons::json &headers = jsoncons::json::object()) {
    return JsMock(js::MockFetchSpec{std::string(pattern), status,
                                    std::string(body), headers});
  }

  Derived &JsSpy(std::string_view path) {
    add_step(std::make_shared<JsSpyStep>(path));
    return self();
  }

  Derived &JsDebug(std::string_view key = "", InsertOptions insert_opts = {}) {
    add_step(std::make_shared<JsDebugStep>(key, insert_opts));
    return self();
  }

  Derived &JsShimState(std::string_view key = "",
                       InsertOptions insert_opts = {}) {
    add_step(std::make_shared<JsShimStateStep>(key, insert_opts));
    return self();
  }

private:
  static SelectorPtr parse_selector_or_throw(std::string_view selector,
                                             std::string_view err_prefix) {
    if (selector.empty()) {
      return nullptr;
    }
    SelectorPtr sel_ptr = SelectorParser::Create(std::string(selector));
    if (!sel_ptr) {
      std::string msg;
      msg.reserve(err_prefix.size() + selector.size());
      msg.append(err_prefix);
      msg.append(selector);
      throw std::runtime_error(std::move(msg));
    }
    return sel_ptr;
  }

  Derived &self() { return static_cast<Derived &>(*this); }
};

class ScraperBuilder final : public ScraperBuilderBase<ScraperBuilder> {
public:
  using ScraperBuilderBase<ScraperBuilder>::ScraperBuilderBase;
};

} // namespace scraper
