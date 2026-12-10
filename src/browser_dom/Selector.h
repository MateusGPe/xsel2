#pragma once

#include "DomBackend.h"
#include "Platform.h"
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

class LXQ_API Selector {
public:
  using NodeSet = std::set<lxq::NativeNodePtr>;
  using NodeList = std::vector<lxq::NativeNodePtr>;

  explicit Selector(std::string css) : css_(std::move(css)) {}
  virtual ~Selector() = default;

  [[nodiscard]] virtual bool matches(lxq::NativeNodePtr node) const;
  [[nodiscard]] virtual bool matches(lxq::NativeNodePtr node,
                                     lxq::NativeNodePtr /*scope*/) const {
    return matches(node);
  }
  [[nodiscard]] virtual std::string toString() const { return css_; }
  [[nodiscard]] virtual NodeSet Filter(NodeSet nodes) const;
  [[nodiscard]] virtual NodeSet MatchAll(lxq::NativeNodePtr node) const;
  [[nodiscard]] virtual NodeList MatchAllOrdered(lxq::NativeNodePtr node) const;

private:
  std::string css_;
};

using SelectorPtr = std::shared_ptr<Selector>;

class LXQ_API SelectorParser {
public:
  [[nodiscard]] static SelectorPtr Create(std::string_view css);
};
