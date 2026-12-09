#pragma once

#include "python/json_py_bridge.hpp"
#include "scraper/scraper.hpp"
#include <memory>
#include <pybind11/pybind11.h>
#include <string>

namespace xsel::python {

namespace py = pybind11;

class DocumentPy {
public:
  Document doc;

  static std::shared_ptr<DocumentPy> from_string(const std::string &html) {
    py::gil_scoped_release release;
    auto d = std::make_shared<DocumentPy>();
    d->doc.parseMemory(html);
    return d;
  }

  static std::shared_ptr<DocumentPy> from_file(const std::string &path) {
    py::gil_scoped_release release;
    auto d = std::make_shared<DocumentPy>();
    if (!d->doc.parse(path)) {
      throw std::runtime_error("Failed to open or parse HTML file: " + path);
    }
    return d;
  }
};

class ScraperPy final : public scraper::ScraperBuilderBase<ScraperPy> {
public:
  using scraper::ScraperBuilderBase<ScraperPy>::ScraperBuilderBase;

  py::object from_string_py(const std::string &content) {
    jsoncons::json res;
    {
      py::gil_scoped_release release;
      res = scrape_from_string(content);
    }
    return json_to_python(res);
  }

  py::object from_file_py(const std::string &filename) {
    jsoncons::json res;
    {
      py::gil_scoped_release release;
      res = scrape_from_file(filename);
    }
    return json_to_python(res);
  }

  py::object from_document_py(DocumentPy &doc_py) {
    jsoncons::json result = jsoncons::json::object();
    {
      py::gil_scoped_release release;
      if (doc_py.doc.isValid()) {
        scrape_document(doc_py.doc, result, "document");
      }
    }
    return json_to_python(result);
  }
};

inline xsel::query::JsonParseOptions make_json_parse_options(
    bool allow_comments, bool allow_trailing_comma, bool allow_inf_and_nan,
    bool lossless_number, int max_nesting_depth) {
  xsel::query::JsonParseOptions opts;
  opts.allow_comments = allow_comments;
  opts.allow_trailing_comma = allow_trailing_comma;
  opts.allow_inf_and_nan = allow_inf_and_nan;
  opts.lossless_number = lossless_number;
  opts.max_nesting_depth = max_nesting_depth;
  return opts;
}

void register_scraper_bindings(py::module_ &m);
void register_utility_bindings(py::module_ &m);
#ifdef XSEL_USE_WARC
void register_warc_bindings(py::module_ &m);
#endif

} // namespace xsel::python
