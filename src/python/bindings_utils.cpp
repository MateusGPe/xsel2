#include "python/bindings_internal.hpp"
#include "common/ahocorasick.hpp"
#include "digger/digger.hpp"
#include "query/json_query.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/spec/spec_loader.hpp"
#include "scraper/spec/yaml_codec.hpp"
#include <pybind11/stl.h>

namespace xsel::python {

namespace {

py::dict scrapers_to_py_dict(
    absl::flat_hash_map<std::string, scraper::ScraperBuilder> &parsed) {
  py::dict out;
  for (auto &[name, builder] : parsed) {
    ScraperPy py_scraper;
    py_scraper.set_extractors(builder.get_extractors());
    py_scraper.set_finalize_steps(builder.get_finalize_steps());
    py_scraper.set_spec(builder.spec());
    out[py::str(name)] = py::cast(std::move(py_scraper));
  }
  return out;
}

} // namespace

void register_utility_bindings(py::module_ &m) {
  py::class_<scraper::InsertOptions>(m, "InsertOptions")
      .def(py::init<>())
      .def_readwrite("mode", &scraper::InsertOptions::mode)
      .def_readwrite("allow_empty", &scraper::InsertOptions::allow_empty)
      .def_readwrite("nested_path", &scraper::InsertOptions::nested_path);

  py::class_<AhoCorasick>(m, "AhoCorasick")
      .def(py::init<>())
      .def("add_pattern", &AhoCorasick::AddPattern, py::arg("pattern"))
      .def("build", &AhoCorasick::Compile)
      .def("clear", &AhoCorasick::Clear)
      .def("pattern_count", &AhoCorasick::PatternCount)
      .def(
          "contains_any",
          [](const AhoCorasick &ac, const std::string &text) {
            py::gil_scoped_release release;
            return ac.HasAnyPattern(text);
          },
          py::arg("text"))
      .def(
          "has_all",
          [](const AhoCorasick &ac, const std::string &text) {
            py::gil_scoped_release release;
            return ac.HasAllPatterns(text);
          },
          py::arg("text"))
      .def(
          "search",
          [](const AhoCorasick &ac, const std::string &text) {
            AhoCorasick::MatchList matches;
            {
              py::gil_scoped_release release;
              ac.Find(text, matches);
            }
            py::list out(matches.size());
            py::ssize_t idx = 0;
            for (const auto &match : matches) {
              out[idx++] = py::make_tuple(
                  match.start, match.start + match.length,
                  text.substr(match.start, match.length), match.pattern_id);
            }
            return out;
          },
          py::arg("text"));

  m.def(
      "parse_js",
      [](const std::string &source, bool simplify) {
        jsoncons::json res;
        {
          py::gil_scoped_release release;
          res = digger::parse_object(source, simplify);
        }
        return xsel::python::json_to_python(res);
      },
      py::arg("source"), py::arg("simplify") = true);

  m.def(
      "json_parse",
      [](const std::string &text, bool allow_comments,
         bool allow_trailing_comma, bool allow_inf_and_nan,
         bool lossless_number, int max_nesting_depth, bool lenient,
         bool simplify) {
        jsoncons::json res;
        {
          py::gil_scoped_release release;
          if (lenient) {
            res = digger::parse_object(text, simplify);
          } else {
            res = xsel::query::parse_json(
                text, make_json_parse_options(
                          allow_comments, allow_trailing_comma,
                          allow_inf_and_nan, lossless_number,
                          max_nesting_depth));
          }
        }
        return xsel::python::json_to_python(res);
      },
      py::arg("text"), py::arg("allow_comments") = false,
      py::arg("allow_trailing_comma") = false,
      py::arg("allow_inf_and_nan") = false, py::arg("lossless_number") = false,
      py::arg("max_nesting_depth") = 1024, py::arg("lenient") = false,
      py::arg("simplify") = true);

  m.def(
      "jmespath_eval",
      [](py::object data, const std::string &expr) {
        const jsoncons::json doc = xsel::python::python_to_json(data);
        jsoncons::json res;
        {
          py::gil_scoped_release release;
          res = xsel::query::evaluate_jmespath(doc, expr);
        }
        return xsel::python::json_to_python(res);
      },
      py::arg("data"), py::arg("expr"));

  m.def(
      "jsonpath_query",
      [](py::object data, const std::string &expr) {
        const jsoncons::json doc = xsel::python::python_to_json(data);
        jsoncons::json res;
        {
          py::gil_scoped_release release;
          res = xsel::query::evaluate_jsonpath(doc, expr);
        }
        return xsel::python::json_to_python(res);
      },
      py::arg("data"), py::arg("expr"));

  m.def(
      "json_schema_validate",
      [](py::object data, py::object schema) {
        const jsoncons::json doc = xsel::python::python_to_json(data);
        const jsoncons::json s = xsel::python::python_to_json(schema);
        std::vector<std::string> errors;
        bool ok = false;
        {
          py::gil_scoped_release release;
          ok = xsel::query::validate_json_schema(doc, s, &errors);
        }
        return py::make_tuple(ok, errors);
      },
      py::arg("data"), py::arg("schema"));

  m.def(
      "parse_dsl_string",
      [](const std::string &dsl_content) {
        absl::flat_hash_map<std::string, scraper::ScraperBuilder> parsed;
        {
          py::gil_scoped_release release;
          scraper::dsl::DslParser parser;
          parsed = parser.parse(dsl_content);
        }
        return scrapers_to_py_dict(parsed);
      },
      py::arg("dsl_content"));

  m.def(
      "load_scrapers",
      [](const std::string &filepath) {
        absl::flat_hash_map<std::string, scraper::ScraperBuilder> parsed;
        {
          py::gil_scoped_release release;
          parsed = scraper::spec::load_scrapers_file(filepath);
        }
        return scrapers_to_py_dict(parsed);
      },
      py::arg("filepath"));

  m.def(
      "parse_json_string",
      [](const std::string &json_content) {
        absl::flat_hash_map<std::string, scraper::ScraperBuilder> parsed;
        {
          py::gil_scoped_release release;
          parsed = scraper::spec::parse_scrapers_json(json_content);
        }
        return scrapers_to_py_dict(parsed);
      },
      py::arg("json_content"));

  m.def(
      "parse_yaml_string",
      [](const std::string &yaml_content) {
        absl::flat_hash_map<std::string, scraper::ScraperBuilder> parsed;
        {
          py::gil_scoped_release release;
          parsed = scraper::spec::parse_scrapers_yaml(yaml_content);
        }
        return scrapers_to_py_dict(parsed);
      },
      py::arg("yaml_content"));

  m.def(
      "scrape_many",
      [](const py::dict &scrapers, const std::string &html) {
        struct Task {
          py::handle key_obj;
          std::string name;
          ScraperPy *scraper;
          jsoncons::json result;
        };
        std::vector<Task> tasks;
        tasks.reserve(scrapers.size());
        for (const auto &item : scrapers) {
          tasks.push_back(Task{item.first, item.first.cast<std::string>(),
                               &item.second.cast<ScraperPy &>(),
                               jsoncons::json::object()});
        }
        {
          py::gil_scoped_release release;
          Document doc;
          doc.parseMemory(html);
          if (doc.isValid()) {
            for (auto &t : tasks) {
              t.scraper->scrape_document(doc, t.result, t.name);
            }
          }
        }
        py::dict out;
        for (const auto &t : tasks) {
          out[t.key_obj] = xsel::python::json_to_python(t.result);
        }
        return out;
      },
      py::arg("scrapers"), py::arg("html"));

}

} // namespace xsel::python
