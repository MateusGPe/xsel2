#pragma once

#include <chrono>
#include <jsoncons/json.hpp>
#include <string>

namespace xsel::wasm {

inline std::string dump_envelope(jsoncons::json &res, bool ok,
                                 double elapsed_ms) {
  res.insert_or_assign("ok", ok);
  res.insert_or_assign("elapsedMs", elapsed_ms);
  std::string dumped;
  res.dump(dumped);
  return dumped;
}

inline std::string make_envelope(bool ok, const std::string &output,
                                 const std::string &error, double elapsed_ms) {
  jsoncons::json res = jsoncons::json::object();
  res.insert_or_assign("output", output);
  res.insert_or_assign("error", error);
  return dump_envelope(res, ok, elapsed_ms);
}

inline double elapsed_since(std::chrono::steady_clock::time_point start) {
  const auto end = std::chrono::steady_clock::now();
  return std::chrono::duration<double, std::milli>(end - start).count();
}

} // namespace xsel::wasm
