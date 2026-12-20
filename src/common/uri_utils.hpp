#pragma once

#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace xsel::common {

/// Parsed components of an RFC 3986 URI or URI-reference.
struct UriParts {
  std::string scheme;
  std::string userinfo;
  std::string host;
  std::string port;
  std::string path;
  std::string query;
  std::string fragment;
  bool has_authority{false};
  bool has_query{false};
  bool has_fragment{false};
};

namespace detail {

[[nodiscard]] inline bool is_scheme_char(unsigned char c,
                                         bool first) noexcept {
  if (std::isalpha(c)) {
    return true;
  }
  if (first) {
    return false;
  }
  return std::isdigit(c) || c == '+' || c == '-' || c == '.';
}

[[nodiscard]] inline bool has_control_or_space(std::string_view s) noexcept {
  for (char raw_c : s) {
    const auto c = static_cast<unsigned char>(raw_c);
    if (c <= 0x20 || c == 0x7F) {
      return true;
    }
  }
  return false;
}

inline void pop_last_segment(std::string &out) {
  const size_t slash = out.rfind('/');
  if (slash != std::string::npos) {
    out.resize(slash);
  } else {
    out.clear();
  }
}

[[nodiscard]] inline bool is_valid_port(std::string_view port) noexcept {
  for (char raw_c : port) {
    const auto c = static_cast<unsigned char>(raw_c);
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

/// RFC 3986 Section 5.2.4 remove_dot_segments.
[[nodiscard]] inline std::string remove_dot_segments(std::string_view input) {
  std::string_view in = input;
  std::string out;
  out.reserve(in.size());

  while (!in.empty()) {
    if (in.starts_with("../")) {
      in.remove_prefix(3);
    } else if (in.starts_with("./")) {
      in.remove_prefix(2);
    } else if (in.starts_with("/./")) {
      in.remove_prefix(2);
    } else if (in == "/.") {
      in = "/";
    } else if (in.starts_with("/../")) {
      in.remove_prefix(3);
      pop_last_segment(out);
    } else if (in == "/..") {
      in = "/";
      pop_last_segment(out);
    } else if (in == "." || in == "..") {
      in = {};
    } else {
      const size_t start = (in.front() == '/') ? 1 : 0;
      const size_t next_slash = in.find('/', start);
      if (next_slash == std::string_view::npos) {
        out.append(in);
        in = {};
      } else {
        out.append(in.substr(0, next_slash));
        in.remove_prefix(next_slash);
      }
    }
  }
  return out;
}

/// RFC 3986 Section 5.2.3 merge.
[[nodiscard]] inline std::string merge_paths(const UriParts &base,
                                             std::string_view ref_path) {
  if (base.has_authority && base.path.empty()) {
    std::string out = "/";
    out.append(ref_path);
    return out;
  }
  const size_t last_slash = base.path.rfind('/');
  if (last_slash == std::string::npos) {
    return std::string(ref_path);
  }
  std::string out = base.path.substr(0, last_slash + 1);
  out.append(ref_path);
  return out;
}

} // namespace detail

/// Parses an RFC 3986 URI or relative reference, tolerating unencoded '[' / ']'
/// in query strings. Returns std::nullopt on invalid scheme or control chars.
[[nodiscard]] inline std::optional<UriParts> parse_uri(std::string_view uri) {
  if (detail::has_control_or_space(uri)) {
    return std::nullopt;
  }

  UriParts out;
  std::string_view rest = uri;

  if (const size_t hash = rest.find('#'); hash != std::string_view::npos) {
    out.has_fragment = true;
    out.fragment = std::string(rest.substr(hash + 1));
    rest = rest.substr(0, hash);
  }

  if (const size_t q = rest.find('?'); q != std::string_view::npos) {
    out.has_query = true;
    out.query = std::string(rest.substr(q + 1));
    rest = rest.substr(0, q);
  }

  // Scheme: before first '/', '?', '#', if ':' appears with valid scheme chars.
  const size_t slash = rest.find('/');
  const size_t colon = rest.find(':');
  if (colon != std::string_view::npos &&
      (slash == std::string_view::npos || colon < slash)) {
    const std::string_view cand = rest.substr(0, colon);
    if (cand.empty()) {
      return std::nullopt;
    }
    for (size_t i = 0; i < cand.size(); ++i) {
      if (!detail::is_scheme_char(static_cast<unsigned char>(cand[i]),
                                  i == 0)) {
        return std::nullopt;
      }
    }
    out.scheme = std::string(cand);
    rest = rest.substr(colon + 1);
  }

  if (rest.starts_with("//")) {
    out.has_authority = true;
    rest.remove_prefix(2);
    const size_t path_start = rest.find('/');
    std::string_view auth = (path_start == std::string_view::npos)
                                ? rest
                                : rest.substr(0, path_start);
    rest = (path_start == std::string_view::npos) ? std::string_view{}
                                                  : rest.substr(path_start);

    if (const size_t at = auth.rfind('@'); at != std::string_view::npos) {
      out.userinfo = std::string(auth.substr(0, at));
      auth = auth.substr(at + 1);
    }

    if (!auth.empty() && auth.front() == '[') {
      const size_t close_br = auth.find(']');
      if (close_br == std::string_view::npos) {
        return std::nullopt;
      }
      out.host = std::string(auth.substr(0, close_br + 1));
      if (close_br + 1 < auth.size()) {
        if (auth[close_br + 1] != ':') {
          return std::nullopt;
        }
        const std::string_view port = auth.substr(close_br + 2);
        if (!detail::is_valid_port(port)) {
          return std::nullopt;
        }
        out.port = std::string(port);
      }
    } else if (const size_t port_colon = auth.rfind(':');
               port_colon != std::string_view::npos) {
      const std::string_view port = auth.substr(port_colon + 1);
      if (!detail::is_valid_port(port)) {
        return std::nullopt;
      }
      out.host = std::string(auth.substr(0, port_colon));
      out.port = std::string(port);
    } else {
      out.host = std::string(auth);
    }
  }

  out.path = std::string(rest);
  return out;
}

/// Recomposes a UriParts struct into a URI string per RFC 3986 Section 5.3.
[[nodiscard]] inline std::string save_uri(const UriParts &u) {
  std::string out;
  if (!u.scheme.empty()) {
    out.append(u.scheme);
    out.push_back(':');
  }
  if (u.has_authority) {
    out.append("//");
    if (!u.userinfo.empty()) {
      out.append(u.userinfo);
      out.push_back('@');
    }
    out.append(u.host);
    if (!u.port.empty()) {
      out.push_back(':');
      out.append(u.port);
    }
  }
  out.append(u.path);
  if (u.has_query || !u.query.empty()) {
    out.push_back('?');
    out.append(u.query);
  }
  if (u.has_fragment || !u.fragment.empty()) {
    out.push_back('#');
    out.append(u.fragment);
  }
  return out;
}

/// Resolves a URI reference against a base URI per RFC 3986 Section 5.2.
[[nodiscard]] inline std::string resolve_uri(std::string_view ref,
                                             std::string_view base) {
  if (base.empty()) {
    return std::string(ref);
  }
  auto r = parse_uri(ref);
  auto b = parse_uri(base);
  if (!r || !b) {
    return std::string(ref);
  }

  UriParts t;
  auto copy_authority_and_path = [&](const UriParts &src) {
    t.has_authority = src.has_authority;
    t.userinfo = src.userinfo;
    t.host = src.host;
    t.port = src.port;
    t.path = detail::remove_dot_segments(src.path);
    t.has_query = src.has_query;
    t.query = src.query;
  };

  if (!r->scheme.empty()) {
    t.scheme = r->scheme;
    copy_authority_and_path(*r);
  } else {
    if (r->has_authority) {
      copy_authority_and_path(*r);
    } else {
      if (r->path.empty()) {
        t.path = b->path;
        if (r->has_query) {
          t.has_query = true;
          t.query = r->query;
        } else {
          t.has_query = b->has_query;
          t.query = b->query;
        }
      } else {
        t.path = detail::remove_dot_segments(
            r->path.front() == '/' ? std::string_view(r->path)
                                   : std::string_view(
                                         detail::merge_paths(*b, r->path)));
        t.has_query = r->has_query;
        t.query = r->query;
      }
      t.has_authority = b->has_authority;
      t.userinfo = b->userinfo;
      t.host = b->host;
      t.port = b->port;
    }
    t.scheme = b->scheme;
  }
  t.has_fragment = r->has_fragment;
  t.fragment = r->fragment;
  return save_uri(t);
}

} // namespace xsel::common
