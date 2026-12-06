#pragma once

#include "scraper/merge.hpp"
#include "scraper/step.hpp"
#include <absl/container/flat_hash_map.h>
#include <jsoncons/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scraper {

enum class ValueType { String, Int, Float, Number, Bool, Auto };

[[nodiscard]] ValueType parse_value_type_name(std::string_view type_name);

/// Coerces a raw string into a typed `jsoncons::json` according to `type`.
[[nodiscard]] jsoncons::json coerce_string_to_json(std::string_view s,
                                                   ValueType type);

/// Normalizes a messy numeric string (e.g., "$1,299.90", "(42.5)", or
/// "1.2M" with compact=true) into a canonical ASCII number string, or returns
/// std::nullopt if no number found.
[[nodiscard]] std::optional<std::string>
extract_number_string(std::string_view input, std::string_view decimal = ".",
                      std::string_view thousands = ",",
                      bool allow_float = true, bool compact = false,
                      bool si = false, bool si_loose = false);

class ParseNumberStep final : public Step {
public:
  ParseNumberStep(std::string_view decimal = ".",
                  std::string_view thousands = ",", bool allow_float = true,
                  std::string_view key = "", InsertOptions opts = {},
                  bool compact = false, bool si = false, bool si_loose = false)
      : decimal_(decimal), thousands_(thousands), allow_float_(allow_float),
        key_(key), opts_(opts), compact_(compact), si_(si),
        si_loose_(si_loose) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string decimal_;
  std::string thousands_;
  bool allow_float_;
  std::string key_;
  InsertOptions opts_;
  bool compact_;
  bool si_;
  bool si_loose_;
};

class ParseDurationStep final : public Step {
public:
  ParseDurationStep(std::string_view key = "",
                    std::string_view unit = "seconds", InsertOptions opts = {});

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  enum class Unit { Seconds, Milliseconds, Minutes };
  std::string key_;
  Unit unit_;
  InsertOptions opts_;
};

class CastValuesStep final : public Step {
public:
  CastValuesStep(ValueType target_type, std::string_view key = "",
                 std::optional<jsoncons::json> default_val = std::nullopt,
                 InsertOptions opts = {})
      : target_type_(target_type), key_(key),
        default_val_(std::move(default_val)), opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  ValueType target_type_;
  std::string key_;
  std::optional<jsoncons::json> default_val_;
  InsertOptions opts_;
};

class CastKeysStep final : public JsonTransformStep {
public:
  explicit CastKeysStep(absl::flat_hash_map<std::string, ValueType> schema)
      : schema_(std::move(schema)) {}

protected:
  [[nodiscard]] jsoncons::json
  transform(const jsoncons::json &input) const override;

private:
  absl::flat_hash_map<std::string, ValueType> schema_;
  [[nodiscard]] jsoncons::json cast_impl(const jsoncons::json &input,
                                         int depth) const;
};

class ParseDateStep final : public Step {
public:
  ParseDateStep(std::string_view fmt = "", std::string_view output = "iso",
                std::string_view key = "", std::string_view tz = "UTC",
                InsertOptions opts = {}, std::string_view now = "")
      : fmt_(fmt), output_(output), key_(key), tz_(tz), opts_(opts),
        now_(now) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string fmt_;
  std::string output_;
  std::string key_;
  std::string tz_;
  InsertOptions opts_;
  std::string now_;
};

class FormatDateStep final : public Step {
public:
  FormatDateStep(std::string_view fmt = "%Y-%m-%dT%H:%M:%SZ",
                 std::string_view tz = "UTC", std::string_view input_fmt = "",
                 std::string_view key = "", InsertOptions opts = {})
      : fmt_(fmt), tz_(tz), input_fmt_(input_fmt), key_(key), opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string fmt_;
  std::string tz_;
  std::string input_fmt_;
  std::string key_;
  InsertOptions opts_;
};

class ParsePriceStep final : public Step {
public:
  ParsePriceStep(std::string_view key = "", std::string_view prefix = "",
                 std::string_view default_currency = "",
                 InsertOptions opts = {})
      : key_(key), prefix_(prefix), default_currency_(default_currency),
        opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string key_;
  std::string prefix_;
  std::string default_currency_;
  InsertOptions opts_;
};

class ParseBytesStep final : public Step {
public:
  ParseBytesStep(std::string_view unit = "bytes", std::string_view key = "",
                 InsertOptions opts = {})
      : unit_(unit), key_(key), opts_(opts) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string unit_;
  std::string key_;
  InsertOptions opts_;
};

#ifdef XSEL_USE_PHONE
class FormatPhoneStep final : public Step {
public:
  explicit FormatPhoneStep(std::string_view default_country = "US",
                           std::string_view style = "e164",
                           bool drop_invalid = true)
      : default_country_(default_country), style_(style),
        drop_invalid_(drop_invalid) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string default_country_;
  std::string style_;
  bool drop_invalid_;
};

class ExtractPhonesStep final : public Step {
public:
  explicit ExtractPhonesStep(std::string_view default_country = "US",
                             std::string_view style = "e164",
                             bool deduplicate = true)
      : default_country_(default_country), style_(style),
        deduplicate_(deduplicate) {}

  void apply(Node node, std::vector<std::string> &values,
             jsoncons::json &dict) override;

private:
  std::string default_country_;
  std::string style_;
  bool deduplicate_;
};
#endif // XSEL_USE_PHONE

} // namespace scraper
