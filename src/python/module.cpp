#include "python/bindings_internal.hpp"

PYBIND11_MODULE(_scraperpy, m) {
  m.doc() = "High-performance HTML/XML scraping and JSON transformation engine";

#ifdef SCRAPERPY_VERSION_INFO
  m.attr("__version__") = SCRAPERPY_VERSION_INFO;
#else
  m.attr("__version__") = "0.8.3";
#endif
#ifdef XSEL_USE_QUICKJS
  m.attr("HAS_QUICKJS") = true;
#else
  m.attr("HAS_QUICKJS") = false;
#endif
#if defined(XSEL_USE_EIDOS) && XSEL_USE_EIDOS
  m.attr("HAS_EIDOS") = true;
#else
  m.attr("HAS_EIDOS") = false;
#endif
#ifdef XSEL_USE_YAML
  m.attr("HAS_YAML") = true;
#else
  m.attr("HAS_YAML") = false;
#endif
#ifdef LXQ_BACKEND_LEXBOR
  m.attr("DOM_BACKEND") = "lexbor";
#else
  m.attr("DOM_BACKEND") = "libxml2";
#endif

  py::enum_<scraper::QueryAllStep::Type>(m, "Value")
      .value("Text", scraper::QueryAllStep::Type::Text)
      .value("OwnText", scraper::QueryAllStep::Type::OwnText)
      .value("Attribute", scraper::QueryAllStep::Type::Attribute)
      .value("ElementExists", scraper::QueryAllStep::Type::ElementExists)
      .value("AttributeExists", scraper::QueryAllStep::Type::AttributeExists)
      .value("Adjacent", scraper::QueryAllStep::Type::AdjacentText)
      .export_values();

  py::enum_<scraper::InsertMode>(m, "InsertMode")
      .value("Default", scraper::InsertMode::Default)
      .value("Overwrite", scraper::InsertMode::Overwrite)
      .value("AppendToList", scraper::InsertMode::AppendToList)
      .value("UniqueSuffix", scraper::InsertMode::UniqueSuffix)
      .value("Merge", scraper::InsertMode::Merge)
      .export_values();

  xsel::python::register_utility_bindings(m);
  xsel::python::register_scraper_bindings(m);
#ifdef XSEL_USE_WARC
  xsel::python::register_warc_bindings(m);
#endif
}
