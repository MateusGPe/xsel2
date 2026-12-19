#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#if defined(__has_include) && __has_include(<fuzzer/FuzzedDataProvider.h>)
#include <fuzzer/FuzzedDataProvider.h>
#else
// Minimal API-compatible fallback for non-Clang standalone replay builds (GCC/MSVC).
class FuzzedDataProvider {
public:
  FuzzedDataProvider(const uint8_t *data, size_t size) noexcept
      : data_ptr_(data), remaining_bytes_(size) {}

  template <typename T>
  T ConsumeIntegralInRange(T min, T max) noexcept {
    static_assert(std::is_integral_v<T>);
    using Unsigned = std::make_unsigned_t<T>;
    Unsigned range = static_cast<Unsigned>(max) - static_cast<Unsigned>(min);
    Unsigned result = 0;
    size_t offset = 0;
    while (offset < sizeof(T) * 8 && (range >> offset) > 0 &&
           remaining_bytes_ != 0) {
      --remaining_bytes_;
      result = (result << 8) | data_ptr_[remaining_bytes_];
      offset += 8;
    }
    if (range != std::numeric_limits<Unsigned>::max()) {
      result = result % (range + 1);
    }
    return static_cast<T>(static_cast<Unsigned>(min) + result);
  }

  template <typename T>
  T ConsumeIntegral() noexcept {
    return ConsumeIntegralInRange<T>(std::numeric_limits<T>::min(),
                                     std::numeric_limits<T>::max());
  }

  bool ConsumeBool() noexcept {
    return (ConsumeIntegral<uint8_t>() & 1u) != 0u;
  }

  template <typename T>
  T ConsumeEnum() noexcept {
    static_assert(std::is_enum_v<T>);
    return static_cast<T>(
        ConsumeIntegralInRange<uint32_t>(0, static_cast<uint32_t>(T::kMaxValue)));
  }

  std::string ConsumeRandomLengthString(size_t max_length) {
    std::string result;
    result.reserve(std::min(max_length, remaining_bytes_));
    for (size_t i = 0; i < max_length && remaining_bytes_ != 0; ++i) {
      char next = static_cast<char>(data_ptr_[0]);
      Advance(1);
      if (next == '\\' && remaining_bytes_ != 0) {
        next = static_cast<char>(data_ptr_[0]);
        Advance(1);
        if (next != '\\') {
          break;
        }
      }
      result.push_back(next);
    }
    return result;
  }

  std::string ConsumeBytesAsString(size_t num_bytes) {
    num_bytes = std::min(num_bytes, remaining_bytes_);
    std::string result(reinterpret_cast<const char *>(data_ptr_), num_bytes);
    Advance(num_bytes);
    return result;
  }

  std::string ConsumeRemainingBytesAsString() {
    return ConsumeBytesAsString(remaining_bytes_);
  }

  size_t remaining_bytes() const noexcept { return remaining_bytes_; }

private:
  void Advance(size_t num_bytes) noexcept {
    data_ptr_ += num_bytes;
    remaining_bytes_ -= num_bytes;
  }

  const uint8_t *data_ptr_;
  size_t remaining_bytes_;
};
#endif

#if defined(XSEL_FUZZ_LIBFUZZER)
extern "C" size_t LLVMFuzzerMutate(uint8_t *Data, size_t Size, size_t MaxSize);
#endif

namespace xsel::fuzz {

inline constexpr size_t kMaxFuzzInputSize = 64u * 1024u;
inline constexpr unsigned int kRawMutationPercent = 15u;

inline void assert_same_string(std::string_view a, std::string_view b,
                               const char *label) noexcept {
  if (a != b) {
    std::fprintf(stderr,
                 "XSEL FUZZ DETERMINISM VIOLATION [%s]: len %zu != %zu\n",
                 label, a.size(), b.size());
    std::abort();
  }
}

inline void assert_same_cstr(const char *a, const char *b,
                             const char *label) noexcept {
  if ((a == nullptr) != (b == nullptr)) {
    std::fprintf(
        stderr,
        "XSEL FUZZ DETERMINISM VIOLATION [%s]: null mismatch (%d vs %d)\n",
        label, a == nullptr ? 1 : 0, b == nullptr ? 1 : 0);
    std::abort();
  }
  if (a != nullptr && std::strcmp(a, b) != 0) {
    std::fprintf(stderr,
                 "XSEL FUZZ DETERMINISM VIOLATION [%s]: output bytes differ\n",
                 label);
    std::abort();
  }
}

inline std::vector<std::string_view>
split_on_delim(std::string_view input, char delim, size_t max_parts) {
  std::vector<std::string_view> parts;
  if (max_parts == 0) {
    return parts;
  }
  size_t start = 0;
  while (parts.size() + 1u < max_parts) {
    const size_t pos = input.find(delim, start);
    if (pos == std::string_view::npos) {
      break;
    }
    parts.push_back(input.substr(start, pos - start));
    start = pos + 1u;
  }
  parts.push_back(input.substr(start));
  return parts;
}

inline std::string_view consume_delimited(std::string_view &cursor,
                                          char delim = '\0') noexcept {
  if (cursor.empty()) {
    return {};
  }
  const size_t pos = cursor.find(delim);
  if (pos == std::string_view::npos) {
    std::string_view out = cursor;
    cursor = {};
    return out;
  }
  std::string_view out = cursor.substr(0, pos);
  cursor.remove_prefix(pos + 1u);
  return out;
}

inline float pick_boundary_float(uint8_t sel, float normal_default) noexcept {
  switch (sel & 0x07u) {
  case 0:
  case 1:
  case 2:
    return normal_default;
  case 3:
    return 0.0f;
  case 4:
    return -1.0f;
  case 5:
    return 1.0f;
  case 6:
    return 1.5f;
  case 7:
    return (sel & 0x08u) != 0u
               ? std::numeric_limits<float>::quiet_NaN()
               : ((sel & 0x10u) != 0u
                      ? std::numeric_limits<float>::infinity()
                      : -std::numeric_limits<float>::infinity());
  default:
    return normal_default;
  }
}

inline uint32_t pick_boundary_u32(uint8_t sel,
                                  uint32_t normal_default) noexcept {
  switch (sel & 0x07u) {
  case 0:
  case 1:
  case 2:
    return normal_default;
  case 3:
    return 0u;
  case 4:
    return 1u;
  case 5:
    return 16u;
  case 6:
    return 64u;
  case 7:
    return (sel & 0x08u) != 0u ? std::numeric_limits<uint32_t>::max() : 512u;
  default:
    return normal_default;
  }
}

inline void split_parts(const uint8_t *data, size_t size, size_t header_len,
                        char delim, std::string &header_out,
                        std::vector<std::string> &parts_out, size_t max_parts) {
  header_out.clear();
  parts_out.clear();
  if (data == nullptr || size == 0) {
    return;
  }
  const size_t hlen = std::min(header_len, size);
  header_out.assign(reinterpret_cast<const char *>(data), hlen);
  const std::string_view rest(reinterpret_cast<const char *>(data + hlen),
                              size - hlen);
  const auto views = split_on_delim(rest, delim, max_parts);
  parts_out.reserve(views.size());
  for (std::string_view v : views) {
    parts_out.emplace_back(v);
  }
}

inline size_t reassemble_parts(uint8_t *out, size_t max_size,
                               std::string_view header,
                               std::span<const std::string> parts,
                               char delim) noexcept {
  if (out == nullptr || max_size == 0) {
    return 0;
  }
  size_t pos = 0;
  const size_t hcopy = std::min(header.size(), max_size);
  if (hcopy > 0) {
    std::memcpy(out + pos, header.data(), hcopy);
    pos += hcopy;
  }
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) {
      if (pos >= max_size) {
        break;
      }
      out[pos++] = static_cast<uint8_t>(delim);
    }
    const size_t avail = max_size - pos;
    const size_t pcopy = std::min(parts[i].size(), avail);
    if (pcopy > 0) {
      std::memcpy(out + pos, parts[i].data(), pcopy);
      pos += pcopy;
    }
  }
  return pos;
}

inline void inject_token(std::minstd_rand &rng, std::string &target,
                         std::span<const std::string_view> tokens,
                         size_t max_len) {
  if (tokens.empty() || max_len == 0) {
    return;
  }
  const std::string_view tok = tokens[rng() % tokens.size()];
  if (tok.empty() || target.size() + tok.size() > max_len) {
    return;
  }
  const size_t pos = target.empty() ? 0 : (rng() % (target.size() + 1u));
  target.insert(pos, tok);
}

#if defined(XSEL_FUZZ_LIBFUZZER)
inline void mutate_component(std::minstd_rand &rng, std::string &comp,
                             size_t max_len,
                             std::span<const std::string_view> tokens) {
  if (max_len == 0) {
    return;
  }
  const unsigned int action = rng() % 4u;
  if (action == 0u && !tokens.empty()) {
    inject_token(rng, comp, tokens, max_len);
    return;
  }
  if (action == 1u && !tokens.empty()) {
    const std::string_view tok = tokens[rng() % tokens.size()];
    if (tok.size() <= max_len) {
      comp.assign(tok);
      return;
    }
  }
  const size_t cap = std::min(max_len, std::max<size_t>(comp.size() + 64u, 64u));
  const size_t orig = std::min(comp.size(), cap);
  comp.resize(cap);
  const size_t new_len =
      LLVMFuzzerMutate(reinterpret_cast<uint8_t *>(comp.data()), orig, cap);
  comp.resize(std::min(new_len, cap));
}

inline size_t custom_mutate_delimited(
    uint8_t *data, size_t size, size_t max_size, unsigned int seed,
    size_t header_len, char delim, size_t max_parts,
    std::span<const std::string_view> primary_tokens,
    std::span<const std::string_view> secondary_tokens) {
  if (data == nullptr || max_size == 0) {
    return 0;
  }
  std::minstd_rand rng(seed);
  if (size <= header_len || (rng() % 100u) < kRawMutationPercent) {
    return LLVMFuzzerMutate(data, size, max_size);
  }

  std::string header;
  std::vector<std::string> parts;
  split_parts(data, size, header_len, delim, header, parts, max_parts);
  if (parts.empty()) {
    return LLVMFuzzerMutate(data, size, max_size);
  }

  const unsigned int choice = rng() % (parts.size() + 1u);
  if (choice == 0u && !header.empty()) {
    const size_t hidx = rng() % header.size();
    header[hidx] = static_cast<char>(rng() & 0xFFu);
  } else {
    const size_t pidx = (choice == 0u) ? 0u : (choice - 1u);
    const auto &toks = (pidx == 0u) ? primary_tokens : secondary_tokens;
    mutate_component(rng, parts[pidx], max_size, toks);
  }
  return reassemble_parts(data, max_size, header, parts, delim);
}

inline size_t custom_crossover_delimited(
    const uint8_t *data1, size_t size1, const uint8_t *data2, size_t size2,
    uint8_t *out, size_t max_out_size, unsigned int seed, size_t header_len,
    char delim, size_t max_parts) {
  if (out == nullptr || max_out_size == 0) {
    return 0;
  }
  if (data1 == nullptr || size1 == 0) {
    if (data2 == nullptr || size2 == 0) {
      return 0;
    }
    const size_t n = std::min(size2, max_out_size);
    std::memcpy(out, data2, n);
    return n;
  }
  if (data2 == nullptr || size2 == 0) {
    const size_t n = std::min(size1, max_out_size);
    std::memcpy(out, data1, n);
    return n;
  }

  std::minstd_rand rng(seed);
  std::string h1;
  std::string h2;
  std::vector<std::string> p1;
  std::vector<std::string> p2;
  split_parts(data1, size1, header_len, delim, h1, p1, max_parts);
  split_parts(data2, size2, header_len, delim, h2, p2, max_parts);

  const size_t count = std::max(p1.size(), p2.size());
  std::vector<std::string> merged;
  merged.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    const bool pick_first = (rng() & 1u) != 0u;
    if (pick_first && i < p1.size()) {
      merged.push_back(p1[i]);
    } else if (i < p2.size()) {
      merged.push_back(p2[i]);
    } else if (i < p1.size()) {
      merged.push_back(p1[i]);
    }
  }
  const std::string_view hdr = ((rng() & 1u) != 0u) ? h1 : h2;
  return reassemble_parts(out, max_out_size, hdr, merged, delim);
}
#endif // XSEL_FUZZ_LIBFUZZER

} // namespace xsel::fuzz
