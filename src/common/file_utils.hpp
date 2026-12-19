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
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec)) {
    throw std::runtime_error("Cannot read directory as file: " + path.string());
  }

  std::ifstream ifs(path, std::ios::binary);
  if (!ifs.is_open()) {
    throw std::runtime_error("Cannot open file: " + path.string());
  }

  std::string data;
  if (std::filesystem::is_regular_file(path, ec) && !ec) {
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
  }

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
