#pragma once

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace xsel::common {

/// Reads an entire file into a byte string, supporting both seekable regular
/// files and non-seekable streams (e.g. FIFOs or `/dev/stdin`).
[[nodiscard]] inline std::string
read_file_bytes(const std::filesystem::path &path) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs.is_open()) {
    throw std::runtime_error("Cannot open file: " + path.string());
  }

  std::string data;
  ifs.seekg(0, std::ios::end);
  const auto sz = ifs.tellg();
  if (sz >= 0) {
    if (sz > 0) {
      data.resize(static_cast<size_t>(sz));
      ifs.seekg(0, std::ios::beg);
      if (!ifs.read(data.data(), sz) && !ifs.eof()) {
        throw std::runtime_error("Failed reading file: " + path.string());
      }
      data.resize(static_cast<size_t>(ifs.gcount()));
    }
    return data;
  }

  ifs.clear();
  ifs.seekg(0, std::ios::beg);
  char buf[65536];
  while (ifs.read(buf, sizeof(buf)) || ifs.gcount() > 0) {
    data.append(buf, static_cast<size_t>(ifs.gcount()));
    if (ifs.eof()) {
      break;
    }
  }
  if (ifs.bad()) {
    throw std::runtime_error("Failed reading stream: " + path.string());
  }
  return data;
}

} // namespace xsel::common
