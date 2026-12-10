#pragma once

#include "Platform.h"
#include <cstddef>
#include <stdexcept>
#include <string>

namespace lxml2 {

class LXQ_API Exception : public std::runtime_error {
public:
  explicit Exception(const std::string &message)
      : std::runtime_error(message) {}
  explicit Exception(const char *message) : std::runtime_error(message) {}
};

class LXQ_API ParseException : public Exception {
public:
  ParseException(const std::string &message, std::size_t offset = 0)
      : Exception(message + " - at: " + std::to_string(offset)),
        offset_(offset) {}

  [[nodiscard]] std::size_t offset() const noexcept { return offset_; }

private:
  std::size_t offset_{0};
};

class LXQ_API InvalidSelectorException : public Exception {
public:
  explicit InvalidSelectorException(const std::string &message)
      : Exception("Invalid selector: " + message) {}
};

class LXQ_API DocumentException : public Exception {
public:
  explicit DocumentException(const std::string &message)
      : Exception("Document error: " + message) {}
};

class LXQ_API XPathException : public Exception {
public:
  explicit XPathException(const std::string &message, std::string code = "")
      : Exception(code.empty() ? message : ("[" + code + "] " + message)),
        code_(std::move(code)) {}

  [[nodiscard]] const std::string &code() const noexcept { return code_; }

private:
  std::string code_;
};

class LXQ_API XPathTypeException : public XPathException {
public:
  explicit XPathTypeException(const std::string &message,
                              std::string code = "XPTY0004")
      : XPathException(message, std::move(code)) {}
};

} // namespace lxml2
