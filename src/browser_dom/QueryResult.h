#pragma once

#include "DomBackend.h"
#include "Node.h"
#include "Platform.h"
#include "Selector.h"
#include <cstddef>
#include <iterator>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

class LXQ_API QueryResult {
public:
  using NodeSet = std::set<lxq::NativeNodePtr>;
  using NodeList = std::vector<lxq::NativeNodePtr>;

  class iterator {
  public:
    using iterator_category = std::random_access_iterator_tag;
    using value_type = Node;
    using difference_type = std::ptrdiff_t;
    using pointer = const Node *;
    using reference = Node;

    iterator() : iter_() {}
    explicit iterator(NodeList::const_iterator it) : iter_(it) {}

    iterator &operator++() {
      ++iter_;
      return *this;
    }
    iterator operator++(int) {
      iterator tmp = *this;
      ++(*this);
      return tmp;
    }
    iterator &operator--() {
      --iter_;
      return *this;
    }
    iterator operator--(int) {
      iterator tmp = *this;
      --(*this);
      return tmp;
    }

    [[nodiscard]] Node operator*() const { return Node(*iter_); }
    [[nodiscard]] bool operator==(const iterator &o) const {
      return iter_ == o.iter_;
    }
    [[nodiscard]] bool operator!=(const iterator &o) const {
      return iter_ != o.iter_;
    }
    [[nodiscard]] bool operator<(const iterator &o) const {
      return iter_ < o.iter_;
    }
    [[nodiscard]] bool operator>(const iterator &o) const {
      return iter_ > o.iter_;
    }
    [[nodiscard]] bool operator<=(const iterator &o) const {
      return iter_ <= o.iter_;
    }
    [[nodiscard]] bool operator>=(const iterator &o) const {
      return iter_ >= o.iter_;
    }

    iterator &operator+=(difference_type n) {
      iter_ += n;
      return *this;
    }
    iterator &operator-=(difference_type n) {
      iter_ -= n;
      return *this;
    }
    [[nodiscard]] iterator operator+(difference_type n) const {
      return iterator(iter_ + n);
    }
    [[nodiscard]] iterator operator-(difference_type n) const {
      return iterator(iter_ - n);
    }
    [[nodiscard]] difference_type operator-(const iterator &o) const {
      return iter_ - o.iter_;
    }
    [[nodiscard]] Node operator[](difference_type n) const {
      return Node(*(iter_ + n));
    }

  private:
    NodeList::const_iterator iter_;
  };

  QueryResult() = default;
  QueryResult(lxq::NativeNodePtr node) {
    if (node != nullptr) {
      nodes_.push_back(node);
    }
  }
  QueryResult(const NodeSet &nodes) : nodes_(nodes.begin(), nodes.end()) {}
  QueryResult(NodeSet &&nodes) noexcept : nodes_(nodes.begin(), nodes.end()) {}
  QueryResult(const NodeList &nodes) : nodes_(nodes) {}
  QueryResult(NodeList &&nodes) noexcept : nodes_(std::move(nodes)) {}
  ~QueryResult() = default;

  [[nodiscard]] iterator begin() const noexcept {
    return iterator(nodes_.begin());
  }
  [[nodiscard]] iterator end() const noexcept { return iterator(nodes_.end()); }

  [[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }
  [[nodiscard]] std::size_t size() const noexcept { return nodes_.size(); }
  [[nodiscard]] std::optional<Node> front() const {
    return nodes_.empty() ? std::nullopt
                          : std::optional<Node>(Node(nodes_.front()));
  }
  [[nodiscard]] std::optional<Node> back() const {
    return nodes_.empty() ? std::nullopt
                          : std::optional<Node>(Node(nodes_.back()));
  }
  [[nodiscard]] Node operator[](std::size_t i) const { return Node(nodes_[i]); }
  [[nodiscard]] std::optional<Node> at(std::size_t i) const {
    return i < nodes_.size() ? std::optional<Node>(Node(nodes_[i]))
                             : std::nullopt;
  }

  [[nodiscard]] QueryResult Find(std::string_view selector) const;
  [[nodiscard]] QueryResult Find(const SelectorPtr &selector) const;

  [[nodiscard]] const NodeList &rawNodes() const noexcept { return nodes_; }

private:
  NodeList nodes_;
};
