#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <string>
#include <string_view>

namespace scraper {

/**
 * Extracts ANSI/NISO Z39.88-2004 (R2010) OpenURL COinS metadata from
 * `<span class="Z3988" title="...">` elements.
 *
 * `format`:
 *   - "spec" (default): Z39.88 ContextObject JSON (`ctx_ver`, `rft_val_fmt`,
 *     `rfr_id`, `rft_id`, `rft`).
 *   - "common": Normalized bibliographic citation object (`type`, `title`,
 *     `container_title`, `authors`, `date`, `volume`, `issue`, `pages`,
 *     `issn`, `isbn`, `doi`, `identifiers`).
 */
class CoinsStep final : public Step {
public:
  CoinsStep(std::string_view key = "", InsertOptions opts = {},
            std::string_view format = "spec")
      : key_(key), opts_(opts), format_(format.empty() ? "spec" : format) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  InsertOptions opts_;
  std::string format_;
};

/**
 * Extracts Microformats2 (`h-*`, `p-*`, `u-*`, `dt-*`, `e-*`) and document
 * `rels` / `rel-urls` per the official Microformats2 parsing specification.
 *
 * `format`:
 *   - "spec" (default): Canonical `mf2json` (`{"items": [...], "rels": {...},
 *     "rel-urls": {...}}`).
 *   - "common": Simplified objects with single-element property arrays
 *     unwrapped.
 */
class MicroformatsStep final : public Step {
public:
  MicroformatsStep(std::string_view key = "", std::string_view base_url = "",
                   InsertOptions opts = {}, std::string_view format = "spec")
      : key_(key), base_url_(base_url), opts_(opts),
        format_(format.empty() ? "spec" : format) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  std::string base_url_;
  InsertOptions opts_;
  std::string format_;
};

/**
 * Extracts W3C RDFa 1.1 Core & Lite structured data (`vocab`, `prefix`,
 * `typeof`, `property`, `resource`, `about`, `content`, `datatype`, `rel`,
 * `rev`).
 *
 * `format`:
 *   - "spec" (default): JSON-LD-compatible RDFa graph nodes (`@id`, `@type`,
 *     expanded property IRIs, typed literals `{"@value", "@type"}`).
 *   - "common": Compact objects using short property/type names and scalar
 *     values.
 */
class RdfaStep final : public Step {
public:
  RdfaStep(std::string_view key = "", bool resolve_urls = false,
           std::string_view base_url = "", InsertOptions opts = {},
           std::string_view format = "spec")
      : key_(key), resolve_urls_(resolve_urls), base_url_(base_url),
        opts_(opts), format_(format.empty() ? "spec" : format) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  bool resolve_urls_;
  std::string base_url_;
  InsertOptions opts_;
  std::string format_;
};

/**
 * Post-processor JsonTransformStep that reshapes extracted metadata into
 * official spec-compliant structures or common-use profiles.
 *
 * `profile`: "common" (default), "spec", "ogp", "dublin_core", "citation",
 *            "robots".
 */
class FormatMetadataStep final : public JsonTransformStep {
public:
  FormatMetadataStep(std::string_view profile = "common",
                     std::string_view source_key = "meta",
                     std::string_view target_key = "")
      : profile_(profile.empty() ? "common" : profile),
        source_key_(source_key), target_key_(target_key) {}

protected:
  [[nodiscard]] jsoncons::json
  transform(const jsoncons::json &input) const override;

private:
  std::string profile_;
  std::string source_key_;
  std::string target_key_;
};

namespace metadata_detail {

struct RawMetaInput {
  std::string title;
  std::string charset;
  std::string lang;
  std::string dir;
  std::string base_href;
  std::vector<std::pair<std::string, std::string>> meta_tags;
  jsoncons::json links_list = jsoncons::json::array();
  jsoncons::json json_ld;
  jsoncons::json json_ld_by_type;
};

[[nodiscard]] jsoncons::json build_spec_meta(const RawMetaInput &in,
                                             bool resolve_urls,
                                             std::string_view base_url);

[[nodiscard]] jsoncons::json spec_meta_to_common(const jsoncons::json &spec);

[[nodiscard]] jsoncons::json
build_link_discovery(lxq::NativeNodePtr root, std::string_view base_url);

} // namespace metadata_detail

} // namespace scraper
