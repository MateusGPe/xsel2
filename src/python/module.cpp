#include "common/ahocorasick.hpp"
#include "digger/digger.hpp"
#include "python/json_py_bridge.hpp"
#include "query/json_query.hpp"
#include "scraper/dsl_parser.hpp"
#include "scraper/scraper.hpp"
#ifdef XSEL_USE_WARC
#include "warc/byte_source.hpp"
#include "warc/warc_pipeline.hpp"
#include "warc/warc_reader.hpp"
#include "warc/warc_record.hpp"
#include "warc/warc_writer.hpp"
#endif
#include <absl/strings/match.h>
#include <iostream>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <string_view>

namespace py = pybind11;

namespace {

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
    return xsel::python::json_to_python(res);
  }

  py::object from_file_py(const std::string &filename) {
    jsoncons::json res;
    {
      py::gil_scoped_release release;
      res = scrape_from_file(filename);
    }
    return xsel::python::json_to_python(res);
  }

  py::object from_document_py(DocumentPy &doc_py) {
    jsoncons::json result = jsoncons::json::object();
    {
      py::gil_scoped_release release;
      if (doc_py.doc.isValid()) {
        scrape_document(doc_py.doc, result, "document");
      }
    }
    return xsel::python::json_to_python(result);
  }
};

class PyBlockContext {
public:
  enum class Kind {
    Tee,
    Each,
    WhenExists,
    UnlessExists,
    WhenMatch,
    Finalize,
  };

  PyBlockContext(py::object parent_obj, ScraperPy &parent, Kind kind,
                 std::string arg1 = "", std::string arg2 = "",
                 bool negate = false,
                 std::optional<std::string> flags = std::nullopt)
      : parent_obj_(std::move(parent_obj)), parent_(&parent), kind_(kind),
        arg1_(std::move(arg1)), arg2_(std::move(arg2)), negate_(negate),
        flags_(std::move(flags)), sub_(std::make_unique<ScraperPy>()) {
    sub_->set_in_block(kind_ != Kind::Finalize);
  }

  ScraperPy &enter() { return *sub_; }

  bool exit(const py::object &exc_type, const py::object & /*exc_val*/,
            const py::object & /*exc_tb*/) {
    if (exc_type.is_none()) {
      commit();
    }
    return false;
  }

  void commit() {
    if (committed_) {
      return;
    }
    committed_ = true;

    const auto &exts = sub_->get_extractors();
    if (exts.size() > 1) {
      throw std::runtime_error(
          "Cannot call select() inside a block (use find() or each() instead).");
    }

    std::vector<std::shared_ptr<scraper::Step>> steps;
    if (!exts.empty() && exts.front()) {
      const auto &ext_steps = exts.front()->steps();
      steps.insert(steps.end(), ext_steps.begin(), ext_steps.end());
    }
    const auto &fin_steps = sub_->get_finalize_steps();
    steps.insert(steps.end(), fin_steps.begin(), fin_steps.end());

    switch (kind_) {
    case Kind::Tee:
      parent_->Tee(std::move(steps));
      break;
    case Kind::Each:
      parent_->Each(arg1_, arg2_, std::move(steps));
      break;
    case Kind::WhenExists:
      parent_->WhenExists(arg1_, std::move(steps), negate_);
      break;
    case Kind::UnlessExists:
      parent_->UnlessExists(arg1_, std::move(steps));
      break;
    case Kind::WhenMatch:
      parent_->WhenMatch(arg1_, std::move(steps), negate_, flags_);
      break;
    case Kind::Finalize:
      parent_->Finalize(std::move(steps));
      break;
    }
  }

private:
  py::object parent_obj_;
  ScraperPy *parent_;
  Kind kind_;
  std::string arg1_;
  std::string arg2_;
  bool negate_;
  std::optional<std::string> flags_;
  std::unique_ptr<ScraperPy> sub_;
  bool committed_ = false;
};

py::object run_or_open_block(const py::object &self_obj,
                             PyBlockContext::Kind kind, const py::object &fn,
                             std::string arg1 = "", std::string arg2 = "",
                             bool negate = false,
                             std::optional<std::string> flags = std::nullopt) {
  auto &self = self_obj.cast<ScraperPy &>();
  auto ctx = std::make_unique<PyBlockContext>(
      self_obj, self, kind, std::move(arg1), std::move(arg2), negate,
      std::move(flags));
  if (fn.is_none()) {
    return py::cast(std::move(ctx));
  }
  fn(py::cast(&ctx->enter(), py::return_value_policy::reference));
  ctx->commit();
  return self_obj;
}

std::vector<std::string> py_str_or_list(const py::object &obj) {
  if (obj.is_none()) {
    return {};
  }
  if (py::isinstance<py::str>(obj)) {
    return {obj.cast<std::string>()};
  }
  return obj.cast<std::vector<std::string>>();
}

std::vector<std::string> py_attr_list(const py::object &obj) {
  if (obj.is_none()) {
    return {};
  }
  if (py::isinstance<py::str>(obj)) {
    std::string s = obj.cast<std::string>();
    if (s.empty()) {
      return {};
    }
    return {std::move(s)};
  }
  return obj.cast<std::vector<std::string>>();
}

scraper::QueryAllStep::Type py_parse_value_type(const py::object &obj) {
  if (py::isinstance<scraper::QueryAllStep::Type>(obj)) {
    return obj.cast<scraper::QueryAllStep::Type>();
  }
  const std::string s = obj.cast<std::string>();
  static constexpr std::array<
      std::pair<std::string_view, scraper::QueryAllStep::Type>, 18>
      kMap = {{
          {"Value.Text", scraper::QueryAllStep::Type::Text},
          {"Text", scraper::QueryAllStep::Type::Text},
          {"text", scraper::QueryAllStep::Type::Text},
          {"Value.OwnText", scraper::QueryAllStep::Type::OwnText},
          {"OwnText", scraper::QueryAllStep::Type::OwnText},
          {"own_text", scraper::QueryAllStep::Type::OwnText},
          {"Value.Attribute", scraper::QueryAllStep::Type::Attribute},
          {"Attribute", scraper::QueryAllStep::Type::Attribute},
          {"attr", scraper::QueryAllStep::Type::Attribute},
          {"Value.ElementExists", scraper::QueryAllStep::Type::ElementExists},
          {"ElementExists", scraper::QueryAllStep::Type::ElementExists},
          {"exists", scraper::QueryAllStep::Type::ElementExists},
          {"Value.AttributeExists", scraper::QueryAllStep::Type::AttributeExists},
          {"AttributeExists", scraper::QueryAllStep::Type::AttributeExists},
          {"attr_exists", scraper::QueryAllStep::Type::AttributeExists},
          {"Value.Adjacent", scraper::QueryAllStep::Type::AdjacentText},
          {"Adjacent", scraper::QueryAllStep::Type::AdjacentText},
          {"adjacent", scraper::QueryAllStep::Type::AdjacentText},
      }};
  for (const auto &[name, val] : kMap) {
    if (s == name) {
      return val;
    }
  }
  throw std::runtime_error("Unknown Value type: " + s);
}

template <bool IsAll>
ScraperPy &py_apply_find(ScraperPy &self, const std::string &sel,
                         const py::object &type_obj, const py::object &attr,
                         bool squish, bool required) {
  std::vector<std::string> attrs = py_attr_list(attr);
  const scraper::QueryAllStep::Type type =
      !type_obj.is_none()
          ? py_parse_value_type(type_obj)
          : (attrs.empty() ? scraper::QueryAllStep::Type::Text
                           : scraper::QueryAllStep::Type::Attribute);
  if constexpr (IsAll) {
    return self.FindAll(sel, type, std::move(attrs), squish, required);
  } else {
    return self.Find(sel, type, std::move(attrs), squish, required);
  }
}

std::optional<jsoncons::json> py_optional_json(const py::object &obj) {
  if (obj.is_none()) {
    return std::nullopt;
  }
  return xsel::python::python_to_json(obj);
}

xsel::query::JsonParseOptions make_json_parse_options(bool allow_comments,
                                                      bool allow_trailing_comma,
                                                      bool allow_inf_and_nan,
                                                      bool lossless_number,
                                                      int max_nesting_depth) {
  xsel::query::JsonParseOptions opts;
  opts.allow_comments = allow_comments;
  opts.allow_trailing_comma = allow_trailing_comma;
  opts.allow_inf_and_nan = allow_inf_and_nan;
  opts.lossless_number = lossless_number;
  opts.max_nesting_depth = max_nesting_depth;
  return opts;
}

xsel::query::CsvOptions make_csv_options(bool assume_header,
                                         const std::string &delimiter,
                                         bool trim) {
  xsel::query::CsvOptions opts;
  opts.assume_header = assume_header;
  opts.delimiter = delimiter.empty() ? ',' : delimiter[0];
  opts.trim = trim;
  return opts;
}

ScraperPy &py_apply_extract_fields(ScraperPy &self, const py::dict &spec,
                                   bool allow_empty) {
  std::vector<scraper::FieldSpec> specs;
  specs.reserve(spec.size());
  for (const auto &item : spec) {
    scraper::FieldSpec fs;
    fs.key = item.first.cast<std::string>();
    if (!py::isinstance<py::dict>(item.second)) {
      fs.selector_str = item.second.cast<std::string>();
      specs.push_back(std::move(fs));
      continue;
    }
    py::dict d = item.second.cast<py::dict>();
    bool has_sel = false;
    bool has_type = false;
    bool has_attr = false;
    for (const auto &kv : d) {
      const std::string fk = kv.first.cast<std::string>();
      py::object fv = py::reinterpret_borrow<py::object>(kv.second);
      if (fk == "sel" || fk == "selector") {
        fs.selector_str = fv.cast<std::string>();
        has_sel = true;
      } else if (fk == "type") {
        fs.type = py_parse_value_type(fv);
        has_type = true;
      } else if (fk == "attr") {
        if (!fv.is_none()) {
          fs.attrs = py_str_or_list(fv);
          has_attr = true;
        }
      } else if (fk == "squish") {
        fs.squish = fv.cast<bool>();
      } else if (fk == "trim") {
        fs.trim = fv.cast<bool>();
      } else if (fk == "first") {
        fs.first_only = fv.cast<bool>();
      } else if (fk == "cast" || fk == "as" || fk == "to") {
        fs.cast = scraper::parse_value_type_name(fv.cast<std::string>());
        fs.cast_explicit = true;
      } else if (fk == "default") {
        fs.default_val = xsel::python::python_to_json(fv);
      } else if (fk == "join") {
        if (!fv.is_none()) {
          fs.join_delim = fv.cast<std::string>();
        }
      } else {
        throw std::runtime_error("extract_fields: unknown field option '" + fk +
                                 "' for '" + fs.key + "'");
      }
    }
    if (!has_sel) {
      throw std::runtime_error(
          "extract_fields: missing 'sel' in field spec for '" + fs.key + "'");
    }
    if (!has_type && has_attr) {
      fs.type = scraper::QueryAllStep::Type::Attribute;
    }
    specs.push_back(std::move(fs));
  }
  scraper::InsertOptions opts;
  opts.allow_empty = allow_empty;
  return self.ExtractFields(std::move(specs), opts);
}

ScraperPy &py_apply_js_blocks(ScraperPy &self, const py::object &prefixes,
                              const py::object &aliases, bool strict = false) {
  std::vector<std::pair<std::string, std::string>> entries;
  if (py::isinstance<py::dict>(prefixes)) {
    for (const auto &item : prefixes.cast<py::dict>()) {
      entries.emplace_back(item.first.cast<std::string>(),
                           item.second.cast<std::string>());
    }
  } else {
    for (const auto &p : py_str_or_list(prefixes)) {
      if (p.size() > 1 && p.back() == '*') {
        std::string prefix = p.substr(0, p.size() - 1);
        std::string key = prefix;
        if (key.size() > 1 && key.back() == '_') {
          key.pop_back();
        }
        entries.emplace_back(std::move(prefix), std::move(key));
      } else {
        entries.emplace_back(p, p);
      }
    }
  }
  if (!aliases.is_none()) {
    for (const auto &item : aliases.cast<py::dict>()) {
      entries.emplace_back(item.first.cast<std::string>(),
                           item.second.cast<std::string>());
    }
  }
  return self.JsBlocksAliased(std::move(entries), strict);
}

py::dict scrapers_to_py_dict(
    absl::flat_hash_map<std::string, scraper::ScraperBuilder> &parsed) {
  py::dict out;
  for (auto &[name, builder] : parsed) {
    ScraperPy py_scraper;
    py_scraper.set_extractors(builder.get_extractors());
    py_scraper.set_finalize_steps(builder.get_finalize_steps());
    out[py::str(name)] = py::cast(std::move(py_scraper));
  }
  return out;
}

#ifdef XSEL_USE_WARC
xsel::warc::WarcFilter make_py_warc_filter(
    const std::string &warc_types, const std::string &status_codes,
    const std::string &content_types, const std::string &url_prefix,
    const std::string &host, size_t max_records, bool strict) {
  xsel::warc::WarcFilter f;
  f.warc_types = xsel::warc::parse_csv_filter(warc_types);
  f.status_ranges = xsel::warc::parse_status_filter(status_codes);
  f.content_types = xsel::warc::parse_csv_filter(content_types);
  f.url_prefix = url_prefix;
  f.host = host;
  f.max_records = max_records;
  f.strict = strict;
  return f;
}

std::unique_ptr<xsel::warc::WarcReader> open_py_warc_reader(
    const py::object &path_or_bytes, bool from_bytes, size_t max_record_bytes) {
  xsel::warc::WarcLimits limits;
  limits.max_record_bytes = max_record_bytes;
  if (from_bytes) {
    std::string raw = path_or_bytes.cast<py::bytes>();
    py::gil_scoped_release release;
    return std::make_unique<xsel::warc::WarcReader>(
        std::make_unique<xsel::warc::MemoryByteSource>(std::move(raw)), limits);
  }
  const std::string path = py::str(path_or_bytes);
  py::gil_scoped_release release;
  return xsel::warc::WarcReader::from_file(path, limits);
}

class PyWarcReader {
public:
  PyWarcReader(const py::object &path_or_bytes, bool from_bytes,
               const std::string &warc_types, const std::string &status_codes,
               const std::string &content_types, const std::string &url_prefix,
               const std::string &host, size_t max_records,
               size_t max_record_bytes, bool strict)
      : reader_(open_py_warc_reader(path_or_bytes, from_bytes, max_record_bytes)),
        filter_(make_py_warc_filter(warc_types, status_codes, content_types,
                                    url_prefix, host, max_records, strict)) {}

  PyWarcReader &iter() { return *this; }
  PyWarcReader &enter() { return *this; }
  void exit(const py::object &, const py::object &, const py::object &) {
    close();
  }
  void close() { reader_.reset(); }

  py::object wacz_metadata() const {
    if (!reader_) {
      return py::none();
    }
    const auto meta = reader_->wacz_metadata();
    if (!meta.has_value()) {
      return py::none();
    }
    py::dict d;
    d["title"] = meta->title;
    d["desc"] = meta->desc;
    d["created"] = meta->created;
    d["software"] = meta->software;
    py::list entries;
    for (const auto &e : meta->archive_entries) {
      entries.append(e);
    }
    d["archive_entries"] = std::move(entries);
    return d;
  }

  bool next_record(xsel::warc::WarcRecord &out) {
    if (!reader_) {
      return false;
    }
    if (filter_.max_records > 0 && count_ >= filter_.max_records) {
      return false;
    }
    while (true) {
      std::string err;
      bool ok = false;
      {
        py::gil_scoped_release release;
        ok = reader_->next(out, err);
      }
      if (!ok) {
        if (!err.empty() && filter_.strict) {
          throw std::runtime_error("WARC parse error: " + err);
        }
        return false;
      }
      if (!xsel::warc::matches_warc_filter(out, filter_)) {
        continue;
      }
      ++count_;
      return true;
    }
  }

  xsel::warc::WarcRecord next() {
    xsel::warc::WarcRecord rec;
    if (!next_record(rec)) {
      throw py::stop_iteration();
    }
    return rec;
  }

private:
  std::unique_ptr<xsel::warc::WarcReader> reader_;
  xsel::warc::WarcFilter filter_;
  size_t count_ = 0;
};

class PyWarcScrapeIter {
public:
  PyWarcScrapeIter(const py::object &path_or_bytes,
                   const py::object &scraper_or_dict, bool from_bytes,
                   const std::string &warc_types,
                   const std::string &status_codes,
                   const std::string &content_types,
                   const std::string &url_prefix, const std::string &host,
                   size_t max_records, size_t max_record_bytes, bool strict,
                   bool include_metadata)
      : reader_(path_or_bytes, from_bytes, warc_types, status_codes,
                content_types, url_prefix, host, max_records, max_record_bytes,
                strict),
        include_metadata_(include_metadata), strict_(strict) {
    if (py::isinstance<ScraperPy>(scraper_or_dict)) {
      single_ = std::make_unique<ScraperPy>(scraper_or_dict.cast<const ScraperPy &>());
    } else if (py::isinstance<py::dict>(scraper_or_dict)) {
      for (const auto &item : scraper_or_dict.cast<py::dict>()) {
        multi_.emplace_back(
            item.first.cast<std::string>(),
            ScraperPy(item.second.cast<const ScraperPy &>()));
      }
    } else {
      throw std::invalid_argument(
          "scrape_warc() expects a ScraperPy or dict[str, ScraperPy]");
    }
  }

  PyWarcScrapeIter &iter() { return *this; }
  PyWarcScrapeIter &enter() { return *this; }
  void exit(const py::object &, const py::object &, const py::object &) {
    reader_.close();
  }
  void close() { reader_.close(); }

  py::object next() {
    xsel::warc::WarcRecord rec;
    if (!reader_.next_record(rec)) {
      throw py::stop_iteration();
    }

    jsoncons::json out_json;
    bool had_error = false;
    std::string err_msg;
    {
      py::gil_scoped_release release;
      try {
        if (single_) {
          ScraperPy local = *single_;
          if (!rec.target_uri.empty()) {
            local.set_js_url(rec.target_uri);
          }
          out_json = local.scrape_from_string(rec.body);
        } else {
          Document doc;
          doc.parseMemory(rec.body);
          out_json = jsoncons::json::object();
          if (doc.isValid()) {
            for (const auto &[name, sc] : multi_) {
              ScraperPy local = sc;
              if (!rec.target_uri.empty()) {
                local.set_js_url(rec.target_uri);
              }
              jsoncons::json sub = jsoncons::json::object();
              local.scrape_document(doc, sub, name);
              out_json.insert_or_assign(name, std::move(sub));
            }
          }
        }
      } catch (const std::exception &e) {
        had_error = true;
        err_msg = e.what();
      }
    }

    if (had_error) {
      if (strict_) {
        throw std::runtime_error(err_msg);
      }
      if (include_metadata_) {
        return xsel::python::json_to_python(
            xsel::warc::make_warc_error_envelope(rec, std::move(err_msg)));
      }
      return py::none();
    }

    if (include_metadata_) {
      return xsel::python::json_to_python(
          xsel::warc::make_warc_envelope(rec, std::move(out_json)));
    }
    return xsel::python::json_to_python(out_json);
  }

private:
  PyWarcReader reader_;
  std::unique_ptr<ScraperPy> single_;
  std::vector<std::pair<std::string, ScraperPy>> multi_;
  bool include_metadata_ = true;
  bool strict_ = false;
};

class PyWarcWriter {
public:
  PyWarcWriter(const std::string &path, const py::object &gzip_obj,
               const std::string &warc_version, const std::string &software,
               bool write_warcinfo) {
    xsel::warc::WarcWriterOptions opts;
    opts.warc_version = warc_version;
    opts.software = software;
    opts.write_warcinfo = write_warcinfo;
    if (!gzip_obj.is_none()) {
      opts.gzip = gzip_obj.cast<bool>();
    }
    writer_ = xsel::warc::WarcWriter::to_file(path, std::move(opts));
  }

  PyWarcWriter &enter() { return *this; }
  void exit(const py::object &, const py::object &, const py::object &) {
    close();
  }

  void write_resource(const std::string &url, const std::string &content_type,
                      const py::bytes &payload, const std::string &date) {
    if (!writer_) {
      throw std::runtime_error("WarcWriter is closed");
    }
    std::string raw = payload;
    py::gil_scoped_release release;
    writer_->write_resource(url, content_type, raw, date);
  }

  void write_response(const std::string &url, int status,
                      const std::string &reason, const py::dict &headers,
                      const py::bytes &body, const std::string &date) {
    if (!writer_) {
      throw std::runtime_error("WarcWriter is closed");
    }
    xsel::warc::HeaderMap hdrs;
    for (auto item : headers) {
      hdrs.insert_or_assign(py::str(item.first).cast<std::string>(),
                            py::str(item.second).cast<std::string>());
    }
    std::string raw = body;
    py::gil_scoped_release release;
    writer_->write_response(url, status, reason, hdrs, raw, date);
  }

  void flush() {
    if (writer_) {
      writer_->flush();
    }
  }

  void close() {
    if (writer_) {
      writer_->close();
      writer_.reset();
    }
  }

private:
  std::unique_ptr<xsel::warc::WarcWriter> writer_;
};
#endif

} // namespace

PYBIND11_MODULE(_scraperpy, m) {
  m.doc() = "High-performance HTML/XML scraping and JSON transformation engine";

#ifdef SCRAPERPY_VERSION_INFO
  m.attr("__version__") = SCRAPERPY_VERSION_INFO;
#else
  m.attr("__version__") = "0.8.1";
#endif
#ifdef XSEL_USE_QUICKJS
  m.attr("HAS_QUICKJS") = true;
#else
  m.attr("HAS_QUICKJS") = false;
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
      .def("contains_any", &AhoCorasick::HasAnyPattern, py::arg("text"))
      .def("has_all", &AhoCorasick::HasAllPatterns, py::arg("text"))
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

  py::class_<DocumentPy, std::shared_ptr<DocumentPy>>(m, "Document")
      .def_static("from_string", &DocumentPy::from_string, py::arg("content"))
      .def_static("from_file", &DocumentPy::from_file, py::arg("filename"));

  py::enum_<scraper::ErrorPolicy>(m, "ErrorPolicy")
      .value("LogAndContinue", scraper::ErrorPolicy::LogAndContinue)
      .value("ThrowOnError", scraper::ErrorPolicy::ThrowOnError)
      .value("CollectErrors", scraper::ErrorPolicy::CollectErrors);

  py::class_<PyBlockContext>(m, "_BlockContext")
      .def("__enter__", &PyBlockContext::enter,
           py::return_value_policy::reference_internal)
      .def("__exit__", &PyBlockContext::exit, py::arg("exc_type"),
           py::arg("exc_val"), py::arg("exc_tb"));

  py::class_<ScraperPy>(m, "ScraperPy")
      .def(py::init<>())
      .def("from_string", &ScraperPy::from_string_py, py::arg("content"))
      .def("from_file", &ScraperPy::from_file_py, py::arg("filename"))
      .def("from_document", &ScraperPy::from_document_py, py::arg("document"))
      .def("set_error_policy",
           [](ScraperPy &self, scraper::ErrorPolicy policy) {
             self.set_error_policy(policy);
           },
           py::arg("policy"))
      .def("error_policy",
           [](const ScraperPy &self) { return self.error_policy(); })
      .def("errors", [](const ScraperPy &self) { return self.errors(); })
      .def("clear_errors", [](ScraperPy &self) { self.clear_errors(); })
      .def("metrics",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(self.metrics().to_json());
           })
      .def("reset_metrics", [](ScraperPy &self) { self.reset_metrics(); })
      .def("set_strict_js",
           [](ScraperPy &self, bool strict) { self.set_strict_js(strict); },
           py::arg("strict") = true)
      .def_property(
          "strict_js", [](const ScraperPy &self) { return self.strict_js(); },
          [](ScraperPy &self, bool strict) { self.set_strict_js(strict); })
      .def("set_max_scan_bytes",
           [](ScraperPy &self, size_t max_bytes) {
             self.set_max_scan_bytes(max_bytes);
           },
           py::arg("max_bytes"))
      .def_property(
          "max_scan_bytes",
          [](const ScraperPy &self) { return self.max_scan_bytes(); },
          [](ScraperPy &self, size_t max_bytes) {
            self.set_max_scan_bytes(max_bytes);
          })
      .def("set_max_digger_tokens",
           [](ScraperPy &self, size_t max_tokens) {
             self.set_max_digger_tokens(max_tokens);
           },
           py::arg("max_tokens"))
      .def_property(
          "max_digger_tokens",
          [](const ScraperPy &self) { return self.max_digger_tokens(); },
          [](ScraperPy &self, size_t max_tokens) {
            self.set_max_digger_tokens(max_tokens);
          })
      .def("set_js_timeout_ms",
           [](ScraperPy &self, size_t ms) { self.set_js_timeout_ms(ms); },
           py::arg("ms"))
      .def("set_js_memory_limit",
           [](ScraperPy &self, size_t bytes) {
             self.set_js_memory_limit(bytes);
           },
           py::arg("bytes"))
      .def("set_js_url",
           [](ScraperPy &self, std::string url) {
             self.set_js_url(std::move(url));
           },
           py::arg("url"))
      .def("set_js_browser_shims",
           [](ScraperPy &self, bool enabled) {
             self.set_js_browser_shims(enabled);
           },
           py::arg("enabled") = true)
      .def("set_js_shim_config",
           [](ScraperPy &self, const py::dict &config) {
             self.set_js_shim_config(
                 scraper::js::json_to_shim_config(xsel::python::python_to_json(config)));
           },
           py::arg("config"))
      .def(
          "set_js_debug",
          [](ScraperPy &self, bool enabled, bool trace_calls,
             bool trace_dom_mutations, bool trace_missing_access,
             std::string_view missing_access_mode, bool capture_console,
             bool echo_console_stderr, size_t max_trace_entries,
             bool detect_mocks) {
            scraper::js::JsDebugConfig cfg;
            if (detect_mocks && enabled) {
              cfg = scraper::js::JsDebugConfig::detect_mocks(echo_console_stderr);
              cfg.max_trace_entries = max_trace_entries;
            } else {
              cfg.enabled = enabled;
              cfg.trace_calls = enabled && trace_calls;
              cfg.trace_dom_mutations = enabled && trace_dom_mutations;
              cfg.trace_missing_access = enabled && trace_missing_access;
              cfg.capture_console = enabled && capture_console;
              cfg.echo_console_stderr = echo_console_stderr;
              cfg.max_trace_entries = max_trace_entries;
              if (missing_access_mode == "stub") {
                cfg.missing_access_mode =
                    scraper::js::MissingAccessMode::AutoStub;
              } else if (missing_access_mode == "strict") {
                cfg.missing_access_mode =
                    scraper::js::MissingAccessMode::StrictThrow;
              } else {
                cfg.missing_access_mode =
                    scraper::js::MissingAccessMode::LogOnly;
              }
            }
            self.set_js_debug(cfg);
          },
          py::arg("enabled") = true, py::arg("trace_calls") = true,
          py::arg("trace_dom_mutations") = true,
          py::arg("trace_missing_access") = true,
          py::arg("missing_access_mode") = "log",
          py::arg("capture_console") = true,
          py::arg("echo_console_stderr") = false,
          py::arg("max_trace_entries") = 4096,
          py::arg("detect_mocks") = false)
      .def(
          "js_mock_value",
          [](ScraperPy &self, std::string_view path, const py::object &val) {
            self.js_mock_value(path, xsel::python::python_to_json(val));
          },
          py::arg("path"), py::arg("value"))
      .def(
          "js_mock_fn",
          [](ScraperPy &self, std::string_view path, std::string_view code) {
            self.js_mock_fn(path, code);
          },
          py::arg("path"), py::arg("code"))
      .def(
          "js_mock_fetch",
          [](ScraperPy &self, std::string_view pattern, int status,
             std::string_view body, const py::object &headers) {
            jsoncons::json hdrs = headers.is_none()
                                      ? jsoncons::json::object()
                                      : xsel::python::python_to_json(headers);
            self.js_mock_fetch(pattern, status, body, hdrs);
          },
          py::arg("pattern"), py::arg("status") = 200, py::arg("body") = "",
          py::arg("headers") = py::none())
      .def(
          "add_js_spy",
          [](ScraperPy &self, std::string_view path) { self.add_js_spy(path); },
          py::arg("path"))
      .def(
          "js_spy",
          [](ScraperPy &self, std::string_view path) -> ScraperPy & {
            return self.JsSpy(path);
          },
          py::arg("path"), py::return_value_policy::reference_internal)
      .def("js_debug_report",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(
                 self.js_debug_report().to_json());
           })
      .def("js_needed_mocks",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(
                 self.js_debug_report().to_json()["needed_mocks"]);
           })
      .def("js_shim_state",
           [](const ScraperPy &self) {
             return xsel::python::json_to_python(
                 self.js_shim_state().to_json());
           })
      .def(
          "js_mock",
          [](ScraperPy &self, std::string_view path,
             const py::object &val) -> ScraperPy & {
            return self.JsMockValue(path, xsel::python::python_to_json(val));
          },
          py::arg("path"), py::arg("value"),
          py::return_value_policy::reference_internal)
      .def("js_debug",
           [](ScraperPy &self, std::string_view key) -> ScraperPy & {
             return self.JsDebug(key);
           },
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("js_shim_state",
           [](ScraperPy &self, std::string_view key) -> ScraperPy & {
             return self.JsShimState(key);
           },
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("exec_scripts", &ScraperPy::ExecScripts,
           py::arg("selector") = "script", py::arg("ignore_errors") = false,
           py::return_value_policy::reference_internal)
      .def("eval_js",
           [](ScraperPy &self, std::string_view code, std::string_view key)
               -> ScraperPy & { return self.EvalJs(code, key); },
           py::arg("code"), py::arg("key") = "",
           py::return_value_policy::reference_internal)
      .def("select", &ScraperPy::Select, py::arg("selector"),
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("text", &ScraperPy::Text, py::arg("own_text") = false,
           py::return_value_policy::reference_internal)
      .def(
          "attr",
          [](ScraperPy &self, const py::object &attr_name) -> ScraperPy & {
            if (py::isinstance<py::str>(attr_name)) {
              return self.Attr(attr_name.cast<std::string>());
            }
            return self.AttrFallback(py_str_or_list(attr_name));
          },
          py::arg("attr_name"), py::return_value_policy::reference_internal)
      .def("find_all", &py_apply_find<true>, py::arg("sel"),
           py::arg("type") = py::none(), py::arg("attr") = py::str(""),
           py::arg("squish") = false, py::arg("required") = false,
           py::return_value_policy::reference_internal)
      .def("find", &py_apply_find<false>, py::arg("sel"),
           py::arg("type") = py::none(), py::arg("attr") = py::str(""),
           py::arg("squish") = true, py::arg("required") = false,
           py::return_value_policy::reference_internal)
      .def("extract_fields", &py_apply_extract_fields, py::arg("spec"),
           py::arg("allow_empty") = false,
           py::return_value_policy::reference_internal)
      .def("fields", &py_apply_extract_fields, py::arg("spec"),
           py::arg("allow_empty") = false,
           py::return_value_policy::reference_internal)
      .def("trim", &ScraperPy::Trim,
           py::return_value_policy::reference_internal)
      .def("squish", &ScraperPy::Squish,
           py::return_value_policy::reference_internal)
      .def("normalize_whitespace", &ScraperPy::Squish,
           py::return_value_policy::reference_internal)
      .def("lower", &ScraperPy::Lower,
           py::return_value_policy::reference_internal)
      .def("upper", &ScraperPy::Upper,
           py::return_value_policy::reference_internal)
      .def("unescape", &ScraperPy::Unescape, py::arg("url_decode") = true,
           py::return_value_policy::reference_internal)
      .def(
          "replace",
          [](ScraperPy &self, const py::object &from_or_mapping,
             const std::string &to_str, bool first_only) -> ScraperPy & {
            if (py::isinstance<py::dict>(from_or_mapping)) {
              py::dict d = from_or_mapping.cast<py::dict>();
              absl::flat_hash_map<std::string, std::string> map;
              map.reserve(d.size());
              for (const auto &kv : d) {
                map.emplace(kv.first.cast<std::string>(),
                            kv.second.cast<std::string>());
              }
              return self.Replace(map);
            }
            return self.Replace(from_or_mapping.cast<std::string>(), to_str,
                                first_only);
          },
          py::arg("from_str"), py::arg("to_str") = "",
          py::arg("first_only") = false,
          py::return_value_policy::reference_internal)
      .def("split", &ScraperPy::Split, py::arg("delimiter"),
           py::arg("keep_empty_parts") = false,
           py::return_value_policy::reference_internal)
      .def("join", &ScraperPy::Join, py::arg("delimiter"),
           py::return_value_policy::reference_internal)
      .def("prepend", &ScraperPy::Prepend, py::arg("prefix_str"),
           py::return_value_policy::reference_internal)
      .def("append", &ScraperPy::Append, py::arg("suffix_str"),
           py::return_value_policy::reference_internal)
      .def("drop_empty", &ScraperPy::DropEmpty, py::arg("also_trim") = true,
           py::return_value_policy::reference_internal)
      .def("substring", &ScraperPy::Substring, py::arg("start_pos"),
           py::arg("length") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("strip_comments", &ScraperPy::StripComments,
           py::arg("multiline") = true, py::arg("single_line") = true,
           py::return_value_policy::reference_internal)
      .def("regex_replace", &ScraperPy::RegexReplace, py::arg("pattern"),
           py::arg("replacement"), py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_filter", &ScraperPy::RegexFilter, py::arg("pattern"),
           py::arg("negate") = false, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_extract", &ScraperPy::RegexExtract, py::arg("pattern"),
           py::arg("group_index") = 0, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_find_all", &ScraperPy::RegexFindAll, py::arg("pattern"),
           py::arg("group_index") = 0, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_groups", &ScraperPy::RegexGroups, py::arg("pattern"),
           py::arg("flags") = std::nullopt, py::arg("prefix") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("filter", &ScraperPy::Filter, py::arg("patterns"),
           py::return_value_policy::reference_internal)
      .def("filter_all", &ScraperPy::FilterAll, py::arg("patterns"),
           py::return_value_policy::reference_internal)
      .def("regex_split", &ScraperPy::RegexSplit, py::arg("pattern"),
           py::arg("keep_empty") = false, py::arg("flags") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("regex_count", &ScraperPy::RegexCount, py::arg("pattern"),
           py::arg("flags") = std::nullopt, py::arg("key") = "",
           py::return_value_policy::reference_internal)
      .def(
          "set",
          [](ScraperPy &self, const std::string &name,
             scraper::InsertOptions opts,
             const std::string &type) -> ScraperPy & {
            return self.Set(name, opts, scraper::parse_value_type_name(type));
          },
          py::arg("name"), py::arg("opts") = scraper::InsertOptions{},
          py::arg("type") = "string",
          py::return_value_policy::reference_internal)
      .def("append_to", &ScraperPy::AppendTo, py::arg("key"),
           py::arg("allow_empty") = false,
           py::return_value_policy::reference_internal)
      .def("count", &ScraperPy::Count, py::arg("dict_key"),
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("first", &ScraperPy::First, py::arg("count") = 1,
           py::return_value_policy::reference_internal)
      .def("last", &ScraperPy::Last, py::arg("count") = 1,
           py::return_value_policy::reference_internal)
      .def("nth", &ScraperPy::Nth, py::arg("index"),
           py::return_value_policy::reference_internal)
      .def("slice", &ScraperPy::Slice, py::arg("start_index"),
           py::arg("end_index_inclusive"),
           py::return_value_policy::reference_internal)
      .def("unique", &ScraperPy::Unique, py::arg("preserve_order") = true,
           py::return_value_policy::reference_internal)
      .def("default", &ScraperPy::Default, py::arg("default_value"),
           py::return_value_policy::reference_internal)
      .def("js_block", &ScraperPy::JsBlock, py::arg("prefix") = "",
           py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("extract_js_block", &ScraperPy::JsBlock, py::arg("prefix") = "",
           py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("js_blocks", &py_apply_js_blocks, py::arg("prefixes"),
           py::arg("aliases") = py::none(), py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("extract_js_blocks", &py_apply_js_blocks, py::arg("prefixes"),
           py::arg("aliases") = py::none(), py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("parse_js", &ScraperPy::ParseJs, py::arg("objname"),
           py::arg("simplify") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("strict") = false,
           py::return_value_policy::reference_internal)
      .def("flatten", &ScraperPy::Flatten,
           py::return_value_policy::reference_internal)
      .def("rename_keys",
           [](ScraperPy &self, const py::object &pairs) -> ScraperPy & {
             absl::flat_hash_map<std::string, std::string> rename_map;
             if (py::isinstance<py::dict>(pairs)) {
               py::dict d = pairs.cast<py::dict>();
               rename_map.reserve(d.size());
               for (const auto &kv : d) {
                 rename_map.emplace(kv.first.cast<std::string>(),
                                    kv.second.cast<std::string>());
               }
             } else {
               const auto list = py_str_or_list(pairs);
               if (list.size() % 2 != 0) {
                 throw std::runtime_error(
                     "rename_keys() requires a dict {old: new} or even-length "
                     "list [old, new, ...]");
               }
               rename_map.reserve(list.size() / 2);
               for (size_t i = 0; i < list.size(); i += 2) {
                 rename_map.emplace(list[i], list[i + 1]);
               }
             }
             return self.RenameKeys(std::move(rename_map));
           },
           py::arg("pairs"), py::return_value_policy::reference_internal)
      .def("merge_keys",
           [](ScraperPy &self, const py::object &source_keys,
              const std::string &target_key) -> ScraperPy & {
             return self.MergeKeys(py_str_or_list(source_keys), target_key);
           },
           py::arg("source_keys"), py::arg("target_key"),
           py::return_value_policy::reference_internal)
      .def("pick_keys", &ScraperPy::PickKeys, py::arg("keys_to_keep"),
           py::return_value_policy::reference_internal)
      .def("omit_keys", &ScraperPy::OmitKeys, py::arg("keys_to_remove"),
           py::return_value_policy::reference_internal)
      .def(
          "debug",
          [](ScraperPy &self, const std::string &prefix, bool print_dict,
             bool print_node) -> ScraperPy & {
            return self.Debug(prefix, print_dict, print_node);
          },
          py::arg("prefix") = "DEBUG: ", py::arg("print_dict") = false,
          py::arg("print_node") = false,
          py::return_value_policy::reference_internal)
      .def("sort_array", &ScraperPy::SortArray, py::arg("ascending") = true,
           py::return_value_policy::reference_internal)
      .def("deduplicate", &ScraperPy::Deduplicate,
           py::return_value_policy::reference_internal)
      .def("jmespath", &ScraperPy::JmesPath, py::arg("expr"),
           py::return_value_policy::reference_internal)
      .def("jsonpath", &ScraperPy::JsonPath, py::arg("expr"),
           py::return_value_policy::reference_internal)
      .def(
          "json_parse",
          [](ScraperPy &self, const std::string &objname, bool allow_comments,
             bool allow_trailing_comma, bool allow_inf_and_nan,
             bool lossless_number, int max_nesting_depth, bool strict,
             bool lenient) -> ScraperPy & {
            return self.JsonParse(
                objname,
                make_json_parse_options(allow_comments, allow_trailing_comma,
                                        allow_inf_and_nan, lossless_number,
                                        max_nesting_depth),
                strict, scraper::InsertOptions{}, lenient);
          },
          py::arg("objname") = "", py::arg("allow_comments") = false,
          py::arg("allow_trailing_comma") = false,
          py::arg("allow_inf_and_nan") = false,
          py::arg("lossless_number") = false,
          py::arg("max_nesting_depth") = 1024, py::arg("strict") = true,
          py::arg("lenient") = false,
          py::return_value_policy::reference_internal)
      .def("json_dump", &ScraperPy::JsonDump, py::arg("pretty") = false,
           py::arg("indent") = 2, py::arg("source_key") = "",
           py::return_value_policy::reference_internal)
      .def(
          "csv_parse",
          [](ScraperPy &self, const std::string &objname, bool assume_header,
             const std::string &delimiter, bool trim,
             bool strict) -> ScraperPy & {
            return self.CsvParse(
                objname, make_csv_options(assume_header, delimiter, trim),
                strict);
          },
          py::arg("objname") = "", py::arg("assume_header") = true,
          py::arg("delimiter") = ",", py::arg("trim") = true,
          py::arg("strict") = true, py::return_value_policy::reference_internal)
      .def(
          "csv_dump",
          [](ScraperPy &self, bool assume_header, const std::string &delimiter,
             bool trim, const std::string &source_key) -> ScraperPy & {
            return self.CsvDump(
                make_csv_options(assume_header, delimiter, trim), source_key);
          },
          py::arg("assume_header") = true, py::arg("delimiter") = ",",
          py::arg("trim") = true, py::arg("source_key") = "",
          py::return_value_policy::reference_internal)
      .def(
          "json_schema",
          [](ScraperPy &self, py::object schema, bool strict,
             const std::string &error_key) -> ScraperPy & {
            return self.JsonSchema(xsel::python::python_to_json(schema), strict,
                                   error_key);
          },
          py::arg("schema"), py::arg("strict") = true,
          py::arg("error_key") = "_schema_errors",
          py::return_value_policy::reference_internal)
      .def("parse_number", &ScraperPy::ParseNumber, py::arg("decimal") = ".",
           py::arg("thousands") = ",", py::arg("allow_float") = true,
           py::arg("key") = "", py::arg("opts") = scraper::InsertOptions{},
           py::arg("compact") = false, py::arg("si") = false,
           py::arg("si_loose") = false,
           py::return_value_policy::reference_internal)
      .def("parse_duration", &ScraperPy::ParseDuration, py::arg("key") = "",
           py::arg("unit") = "seconds",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def(
          "to_int",
          [](ScraperPy &self, const std::string &key,
             const py::object &default_val) -> ScraperPy & {
            return self.ToInt(key, py_optional_json(default_val));
          },
          py::arg("key") = "", py::arg("default_val") = py::none(),
          py::return_value_policy::reference_internal)
      .def(
          "to_float",
          [](ScraperPy &self, const std::string &key,
             const py::object &default_val) -> ScraperPy & {
            return self.ToFloat(key, py_optional_json(default_val));
          },
          py::arg("key") = "", py::arg("default_val") = py::none(),
          py::return_value_policy::reference_internal)
      .def(
          "to_bool",
          [](ScraperPy &self, const std::string &key,
             const py::object &default_val) -> ScraperPy & {
            return self.ToBool(key, py_optional_json(default_val));
          },
          py::arg("key") = "", py::arg("default_val") = py::none(),
          py::return_value_policy::reference_internal)
      .def(
          "cast_keys",
          [](ScraperPy &self, const py::dict &schema) -> ScraperPy & {
            absl::flat_hash_map<std::string, scraper::ValueType> typed;
            typed.reserve(schema.size());
            for (const auto &item : schema) {
              typed.emplace(item.first.cast<std::string>(),
                            scraper::parse_value_type_name(
                                item.second.cast<std::string>()));
            }
            return self.CastKeys(std::move(typed));
          },
          py::arg("schema"), py::return_value_policy::reference_internal)
      .def("resolve_url", &ScraperPy::ResolveUrl, py::arg("base_url"),
           py::return_value_policy::reference_internal)
      .def("url_part", &ScraperPy::UrlPart, py::arg("part"),
           py::return_value_policy::reference_internal)
      .def("query_param", &ScraperPy::QueryParam, py::arg("name"),
           py::arg("default_val") = "",
           py::return_value_policy::reference_internal)
      .def("strip_query", &ScraperPy::StripQuery,
           py::arg("keep_params") = std::vector<std::string>{},
           py::arg("drop_params") = std::vector<std::string>{},
           py::return_value_policy::reference_internal)
      .def("filter_urls", &ScraperPy::FilterUrls,
           py::arg("allowed_domains") = std::vector<std::string>{},
           py::arg("blocked_domains") = std::vector<std::string>{},
           py::arg("allowed_schemes") =
               std::vector<std::string>{"http", "https"},
           py::arg("same_origin_of") = "",
           py::return_value_policy::reference_internal)
      .def("slugify", &ScraperPy::Slugify, py::arg("separator") = "-",
           py::arg("max_len") = std::nullopt,
           py::return_value_policy::reference_internal)
      .def("url_decode", &ScraperPy::UrlDecode,
           py::arg("plus_as_space") = false,
           py::return_value_policy::reference_internal)
      .def("url_encode", &ScraperPy::UrlEncode,
           py::arg("space_as_plus") = false,
           py::return_value_policy::reference_internal)
      .def("set_query_param", &ScraperPy::SetQueryParam, py::arg("name"),
           py::arg("value"), py::return_value_policy::reference_internal)
      .def(
          "merge_query_params",
          [](ScraperPy &self,
             const std::map<std::string, std::string> &params) -> ScraperPy & {
            std::vector<std::pair<std::string, std::string>> vec(params.begin(),
                                                                 params.end());
            return self.MergeQueryParams(std::move(vec));
          },
          py::arg("params"), py::return_value_policy::reference_internal)
      .def("normalize_url", &ScraperPy::NormalizeUrl,
           py::arg("sort_query") = true, py::arg("strip_fragment") = true,
           py::arg("strip_default_port") = true,
           py::return_value_policy::reference_internal)
      .def("html", &ScraperPy::Html, py::arg("outer") = false,
           py::return_value_policy::reference_internal)
      .def(
          "outer_html",
          [](ScraperPy &self) -> ScraperPy & { return self.Html(true); },
          py::return_value_policy::reference_internal)
      .def("tag_name", &ScraperPy::TagName,
           py::return_value_policy::reference_internal)
      .def("classes", &ScraperPy::Classes,
           py::return_value_policy::reference_internal)
      .def("attrs", &ScraperPy::Attrs, py::arg("data_only") = false,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("strip_tags", &ScraperPy::StripTags,
           py::return_value_policy::reference_internal)
      .def("base64_encode", &ScraperPy::Base64Encode,
           py::arg("urlsafe") = false,
           py::return_value_policy::reference_internal)
      .def("base64_decode", &ScraperPy::Base64Decode,
           py::arg("urlsafe") = false,
           py::return_value_policy::reference_internal)
      .def("hash", &ScraperPy::Hash, py::arg("algo") = "fnv1a64",
           py::return_value_policy::reference_internal)
      .def("truncate", &ScraperPy::Truncate, py::arg("max_len"),
           py::arg("suffix") = "...",
           py::return_value_policy::reference_internal)
      .def("strip_control_chars", &ScraperPy::StripControlChars,
           py::arg("keep_newlines") = true,
           py::return_value_policy::reference_internal)
      .def("hex_encode", &ScraperPy::HexEncode,
           py::return_value_policy::reference_internal)
      .def("hex_decode", &ScraperPy::HexDecode,
           py::arg("allow_0x_prefix") = true,
           py::return_value_policy::reference_internal)
      .def("hmac_sha256", &ScraperPy::HmacSha256, py::arg("secret"),
           py::return_value_policy::reference_internal)
      .def("extract_many", &ScraperPy::ExtractMany, py::arg("patterns"),
           py::arg("unique") = true,
           py::return_value_policy::reference_internal)
      .def("sort", &ScraperPy::Sort, py::arg("ascending") = true,
           py::arg("numeric") = false,
           py::return_value_policy::reference_internal)
      .def("reverse", &ScraperPy::Reverse,
           py::return_value_policy::reference_internal)
      .def("zip_keys", &ScraperPy::ZipKeys, py::arg("keys_key"),
           py::arg("values_key"), py::arg("target_key") = "",
           py::return_value_policy::reference_internal)
      .def("xpath", &ScraperPy::XPath, py::arg("expr"), py::arg("attr") = "",
           py::return_value_policy::reference_internal)
#ifdef XSEL_USE_XPATH3
      .def("xpath3", &ScraperPy::XPath3, py::arg("expr"), py::arg("attr") = "",
           py::return_value_policy::reference_internal)
#endif
      .def("table", &ScraperPy::Table, py::arg("key") = "",
           py::arg("header") = true, py::arg("normalize_headers") = false,
           py::arg("trim_cells") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("dl", &ScraperPy::Dl, py::arg("key") = "",
           py::arg("normalize_keys") = false, py::arg("trim_values") = true,
           py::arg("collapse_single") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("lists", &ScraperPy::Lists, py::arg("key") = "",
           py::arg("nested") = true, py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("headings", &ScraperPy::Headings, py::arg("key") = "",
           py::arg("min_level") = 1, py::arg("max_level") = 6,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def(
          "closest",
          [](ScraperPy &self, const std::string &selector,
             const std::string &attr, bool own_text, bool html,
             bool include_self) -> ScraperPy & {
            return self.Closest(selector, attr, own_text, html, include_self);
          },
          py::arg("selector"), py::arg("attr") = "",
          py::arg("own_text") = false, py::arg("html") = false,
          py::arg("include_self") = true,
          py::return_value_policy::reference_internal)
      .def(
          "parent",
          [](ScraperPy &self, const std::string &attr, bool own_text,
             bool html) -> ScraperPy & {
            return self.Parent(attr, own_text, html);
          },
          py::arg("attr") = "", py::arg("own_text") = false,
          py::arg("html") = false, py::return_value_policy::reference_internal)
      .def(
          "siblings",
          [](ScraperPy &self, const std::string &selector,
             const std::string &direction, const std::string &attr,
             bool own_text, bool html) -> ScraperPy & {
            return self.Siblings(selector, direction, attr, own_text, html);
          },
          py::arg("selector") = "", py::arg("direction") = "all",
          py::arg("attr") = "", py::arg("own_text") = false,
          py::arg("html") = false, py::return_value_policy::reference_internal)
      .def("forms", &ScraperPy::Forms, py::arg("key") = "",
           py::arg("include_hidden") = true, py::arg("include_options") = true,
           py::arg("base_url") = "", py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("microdata", &ScraperPy::Microdata, py::arg("key") = "",
           py::arg("resolve_urls") = false, py::arg("base_url") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "raw",
           py::return_value_policy::reference_internal)
      .def("extract_links", &ScraperPy::ExtractLinks, py::arg("key") = "",
           py::arg("base_url") = "", py::arg("unique") = true,
           py::arg("include_rel_links") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "raw",
           py::return_value_policy::reference_internal)
      .def("extract_media", &ScraperPy::ExtractMedia, py::arg("key") = "",
           py::arg("base_url") = "", py::arg("parse_srcset") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("readability", &ScraperPy::Readability, py::arg("key") = "",
           py::arg("include_html") = false, py::arg("include_headings") = true,
           py::arg("min_text_len") = 25,
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("extract_meta", &ScraperPy::ExtractMeta, py::arg("key") = "meta",
           py::arg("include_json_ld") = true,
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("index_json_ld") = false,
           py::arg("format") = "raw", py::arg("resolve_urls") = false,
           py::arg("base_url") = "",
           py::return_value_policy::reference_internal)
      .def("rdfa", &ScraperPy::Rdfa, py::arg("key") = "",
           py::arg("resolve_urls") = false, py::arg("base_url") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "spec",
           py::return_value_policy::reference_internal)
      .def("microformats", &ScraperPy::Microformats, py::arg("key") = "",
           py::arg("base_url") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "spec",
           py::return_value_policy::reference_internal)
      .def("coins", &ScraperPy::Coins, py::arg("key") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::arg("format") = "spec",
           py::return_value_policy::reference_internal)
      .def("format_metadata", &ScraperPy::FormatMetadata,
           py::arg("profile") = "common", py::arg("source_key") = "meta",
           py::arg("target_key") = "",
           py::return_value_policy::reference_internal)
      .def("parse_date", &ScraperPy::ParseDate, py::arg("fmt") = "",
           py::arg("output") = "iso", py::arg("key") = "",
           py::arg("tz") = "UTC", py::arg("opts") = scraper::InsertOptions{},
           py::arg("now") = "", py::return_value_policy::reference_internal)
      .def("unicode_normalize", &ScraperPy::UnicodeNormalize,
           py::arg("form") = "NFC", py::return_value_policy::reference_internal)
      .def("strip_accents", &ScraperPy::StripAccents,
           py::return_value_policy::reference_internal)
      .def("fuzzy_filter", &ScraperPy::FuzzyFilter, py::arg("query"),
           py::arg("threshold") = 0.8, py::arg("algo") = "jaro_winkler",
           py::arg("case_sensitive") = false, py::arg("sort_by_score") = false,
           py::return_value_policy::reference_internal)
      .def("similarity", &ScraperPy::Similarity, py::arg("query"),
           py::arg("algo") = "jaro_winkler", py::arg("case_sensitive") = false,
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("save", &ScraperPy::Save, py::arg("name"),
           py::return_value_policy::reference_internal)
      .def("restore", &ScraperPy::Restore, py::arg("name"),
           py::return_value_policy::reference_internal)
      .def(
          "coalesce_keys",
          [](ScraperPy &self, const py::dict &mapping,
             bool drop_sources) -> ScraperPy & {
            std::vector<scraper::CoalesceKeysStep::Rule> rules;
            rules.reserve(mapping.size());
            for (const auto &item : mapping) {
              rules.emplace_back(
                  item.first.cast<std::string>(),
                  py_str_or_list(
                      py::reinterpret_borrow<py::object>(item.second)));
            }
            return self.CoalesceKeys(std::move(rules), drop_sources);
          },
          py::arg("mapping"), py::arg("drop_sources") = true,
          py::return_value_policy::reference_internal)
      .def("unflatten_keys", &ScraperPy::UnflattenKeys,
           py::arg("separator") = ".",
           py::return_value_policy::reference_internal)
      .def("json_pointer", &ScraperPy::JsonPointer, py::arg("pointer"),
           py::arg("key") = "", py::return_value_policy::reference_internal)
      .def("json_merge_patch", &ScraperPy::JsonMergePatch,
           py::arg("patch_json"), py::return_value_policy::reference_internal)
      .def("json_patch", &ScraperPy::JsonPatch, py::arg("patch_json"),
           py::return_value_policy::reference_internal)
      .def("group_by", &ScraperPy::GroupBy, py::arg("array_key"),
           py::arg("by_key"), py::arg("out_key") = "",
           py::return_value_policy::reference_internal)
      .def("format_date", &ScraperPy::FormatDate,
           py::arg("fmt") = "%Y-%m-%dT%H:%M:%SZ", py::arg("tz") = "UTC",
           py::arg("input_fmt") = "", py::arg("key") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("parse_price", &ScraperPy::ParsePrice, py::arg("key") = "",
           py::arg("prefix") = "", py::arg("default_currency") = "",
           py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def("parse_bytes", &ScraperPy::ParseBytes, py::arg("unit") = "bytes",
           py::arg("key") = "", py::arg("opts") = scraper::InsertOptions{},
           py::return_value_policy::reference_internal)
      .def(
          "query_params",
          [](ScraperPy &self, const py::object &mapping,
             const std::string &default_val) -> ScraperPy & {
            std::vector<scraper::QueryParamsStep::ParamMapping> pairs;
            if (py::isinstance<py::dict>(mapping)) {
              for (const auto &item : mapping.cast<py::dict>()) {
                pairs.emplace_back(item.first.cast<std::string>(),
                                   item.second.cast<std::string>());
              }
            } else {
              for (const auto &p : py_str_or_list(mapping)) {
                pairs.emplace_back(p, p);
              }
            }
            return self.QueryParams(std::move(pairs), default_val);
          },
          py::arg("mapping"), py::arg("default_val") = "",
          py::return_value_policy::reference_internal)
      .def(
          "map_values",
          [](ScraperPy &self, const py::dict &mapping,
             std::optional<std::string> default_val) -> ScraperPy & {
            absl::flat_hash_map<std::string, std::string> map;
            map.reserve(mapping.size());
            for (const auto &item : mapping) {
              map.emplace(item.first.cast<std::string>(),
                          item.second.cast<std::string>());
            }
            return self.MapValues(std::move(map), std::move(default_val));
          },
          py::arg("mapping"), py::arg("default_val") = std::nullopt,
          py::return_value_policy::reference_internal)
      .def("skip_if_exists", &ScraperPy::SkipIfExists, py::arg("selector"),
           py::return_value_policy::reference_internal)
      .def("skip_if_empty", &ScraperPy::SkipIfEmpty,
           py::return_value_policy::reference_internal)
      .def("abort_if_exists", &ScraperPy::AbortIfExists, py::arg("selector"),
           py::arg("key") = "", py::arg("reason") = "",
           py::return_value_policy::reference_internal)
      .def(
          "include",
          [](ScraperPy &self, const ScraperPy &other) -> ScraperPy & {
            return self.Include(other);
          },
          py::arg("other"), py::return_value_policy::reference_internal)
      .def(
          "tee",
          [](const py::object &self_obj, const py::object &fn) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::Tee, fn);
          },
          py::arg("fn") = py::none())
      .def(
          "each",
          [](const py::object &self_obj, const std::string &selector,
             const py::object &fn, const std::string &key) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::Each, fn,
                                     selector, key);
          },
          py::arg("selector"), py::arg("fn") = py::none(), py::arg("key") = "")
      .def(
          "when_exists",
          [](const py::object &self_obj, const std::string &selector,
             const py::object &fn, bool negate) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::WhenExists,
                                     fn, selector, "", negate);
          },
          py::arg("selector"), py::arg("fn") = py::none(),
          py::arg("negate") = false)
      .def(
          "unless_exists",
          [](const py::object &self_obj, const std::string &selector,
             const py::object &fn) -> py::object {
            return run_or_open_block(
                self_obj, PyBlockContext::Kind::UnlessExists, fn, selector);
          },
          py::arg("selector"), py::arg("fn") = py::none())
      .def(
          "when_match",
          [](const py::object &self_obj, const std::string &pattern,
             const py::object &fn, bool negate,
             const std::optional<std::string> &flags) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::WhenMatch,
                                     fn, pattern, "", negate, flags);
          },
          py::arg("pattern"), py::arg("fn") = py::none(),
          py::arg("negate") = false, py::arg("flags") = std::nullopt)
      .def(
          "finalize",
          [](const py::object &self_obj, const py::object &fn) -> py::object {
            return run_or_open_block(self_obj, PyBlockContext::Kind::Finalize,
                                     fn);
          },
          py::arg("fn") = py::none())
      .def(
          "use",
          [](const py::object &self_obj, const py::function &fn) -> py::object {
            fn(self_obj);
            return self_obj;
          },
          py::arg("fn"))
      .def("unescape_html", &ScraperPy::UnescapeHtml,
           py::return_value_policy::reference_internal)
      .def("parse_srcset", &ScraperPy::ParseSrcset, py::arg("mode") = "largest",
           py::return_value_policy::reference_internal)
      .def("css_url", &ScraperPy::CssUrl,
           py::return_value_policy::reference_internal)
      .def("decode_cf_email", &ScraperPy::DecodeCfEmail,
           py::return_value_policy::reference_internal)
      .def("rot13", &ScraperPy::Rot13,
           py::return_value_policy::reference_internal)
      .def("reverse_text", &ScraperPy::ReverseText,
           py::return_value_policy::reference_internal)
      .def("visible_text", &ScraperPy::VisibleText,
           py::return_value_policy::reference_internal)
      .def(
          "parse_devalue",
          [](ScraperPy &self, const std::string &objname, bool strict)
              -> ScraperPy & { return self.ParseDevalue(objname, strict); },
          py::arg("objname") = "", py::arg("strict") = true,
          py::return_value_policy::reference_internal)
      .def(
          "parse_rsc",
          [](ScraperPy &self, const std::string &objname, bool strict)
              -> ScraperPy & { return self.ParseRsc(objname, strict); },
          py::arg("objname") = "", py::arg("strict") = true,
          py::return_value_policy::reference_internal)
      .def(
          "parse_m3u8",
          [](ScraperPy &self, const std::string &objname, bool strict)
              -> ScraperPy & { return self.ParseM3u8(objname, strict); },
          py::arg("objname") = "", py::arg("strict") = true,
          py::return_value_policy::reference_internal)
#ifdef XSEL_USE_AES
      .def(
          "decrypt_aes128",
          [](ScraperPy &self, const std::string &key, const std::string &iv,
             const std::string &encoding, bool unpad) -> ScraperPy & {
            return self.DecryptAes128(key, iv, encoding, unpad);
          },
          py::arg("key"), py::arg("iv") = "", py::arg("encoding") = "raw",
          py::arg("unpad") = true, py::return_value_policy::reference_internal)
#endif
#ifdef XSEL_USE_PHONE
      .def(
          "format_phone",
          [](ScraperPy &self, const std::string &default_country,
             const std::string &style, bool drop_invalid) -> ScraperPy & {
            return self.FormatPhone(default_country, style, drop_invalid);
          },
          py::arg("default_country") = "US", py::arg("style") = "e164",
          py::arg("drop_invalid") = true,
          py::return_value_policy::reference_internal)
      .def(
          "extract_phones",
          [](ScraperPy &self, const std::string &default_country,
             const std::string &style, bool deduplicate) -> ScraperPy & {
            return self.ExtractPhones(default_country, style, deduplicate);
          },
          py::arg("default_country") = "US", py::arg("style") = "e164",
          py::arg("deduplicate") = true,
          py::return_value_policy::reference_internal)
#endif
      ;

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
          scraper::dsl::DslParser parser;
          parsed = parser.parse_file(filepath);
        }
        return scrapers_to_py_dict(parsed);
      },
      py::arg("filepath"));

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

#ifdef XSEL_USE_WARC
  py::class_<xsel::warc::WarcRecord>(m, "WarcRecord")
      .def_readonly("warc_version", &xsel::warc::WarcRecord::warc_version)
      .def_readonly("warc_type", &xsel::warc::WarcRecord::warc_type)
      .def_readonly("record_id", &xsel::warc::WarcRecord::record_id)
      .def_readonly("url", &xsel::warc::WarcRecord::target_uri)
      .def_readonly("date", &xsel::warc::WarcRecord::date)
      .def_readonly("warc_content_type",
                    &xsel::warc::WarcRecord::warc_content_type)
      .def_readonly("content_length", &xsel::warc::WarcRecord::content_length)
      .def_readonly("status", &xsel::warc::WarcRecord::http_status)
      .def_readonly("reason", &xsel::warc::WarcRecord::http_reason)
      .def_readonly("content_type", &xsel::warc::WarcRecord::http_content_type)
      .def_readonly("charset", &xsel::warc::WarcRecord::http_charset)
      .def_property_readonly(
          "body", [](const xsel::warc::WarcRecord &r) { return py::bytes(r.body); })
      .def_property_readonly(
          "text", [](const xsel::warc::WarcRecord &r) { return r.body; })
      .def_property_readonly("warc_headers",
                             [](const xsel::warc::WarcRecord &r) {
                               py::dict d;
                               for (const auto &[k, v] : r.warc_headers) {
                                 d[py::str(k)] = py::str(v);
                               }
                               return d;
                             })
      .def_property_readonly("http_headers",
                             [](const xsel::warc::WarcRecord &r) {
                               py::dict d;
                               for (const auto &[k, v] : r.http_headers) {
                                 d[py::str(k)] = py::str(v);
                               }
                               return d;
                             });

  py::class_<PyWarcReader>(m, "WarcReader")
      .def(py::init<const py::object &, bool, const std::string &,
                    const std::string &, const std::string &,
                    const std::string &, const std::string &, size_t, size_t,
                    bool>(),
           py::arg("path_or_bytes"), py::arg("from_bytes") = false,
           py::arg("warc_types") = "response,resource",
           py::arg("status_codes") = "2xx",
           py::arg("content_types") =
               "text/html,application/xhtml+xml,application/xml,text/xml",
           py::arg("url_prefix") = "", py::arg("host") = "",
           py::arg("max_records") = 0,
           py::arg("max_record_bytes") = 64ULL * 1024ULL * 1024ULL,
           py::arg("strict") = false)
      .def("__iter__", &PyWarcReader::iter, py::return_value_policy::reference_internal)
      .def("__next__", &PyWarcReader::next)
      .def("__enter__", &PyWarcReader::enter, py::return_value_policy::reference_internal)
      .def("__exit__", &PyWarcReader::exit, py::arg("exc_type"),
           py::arg("exc_val"), py::arg("exc_tb"))
      .def("close", &PyWarcReader::close)
      .def_property_readonly("wacz_metadata", &PyWarcReader::wacz_metadata);

  py::class_<PyWarcWriter>(m, "WarcWriter")
      .def(py::init<const std::string &, const py::object &,
                    const std::string &, const std::string &, bool>(),
           py::arg("path"), py::arg("gzip") = py::none(),
           py::arg("warc_version") = "WARC/1.1", py::arg("software") = "xsel2",
           py::arg("write_warcinfo") = true)
      .def("__enter__", &PyWarcWriter::enter,
           py::return_value_policy::reference_internal)
      .def("__exit__", &PyWarcWriter::exit, py::arg("exc_type"),
           py::arg("exc_val"), py::arg("exc_tb"))
      .def("write_resource", &PyWarcWriter::write_resource, py::arg("url"),
           py::arg("content_type"), py::arg("payload"), py::arg("date") = "")
      .def("write_response", &PyWarcWriter::write_response, py::arg("url"),
           py::arg("status") = 200, py::arg("reason") = "OK",
           py::arg("headers") = py::dict(), py::arg("body") = py::bytes(""),
           py::arg("date") = "")
      .def("flush", &PyWarcWriter::flush)
      .def("close", &PyWarcWriter::close);

  py::class_<PyWarcScrapeIter>(m, "_WarcScrapeIter")
      .def("__iter__", &PyWarcScrapeIter::iter, py::return_value_policy::reference_internal)
      .def("__next__", &PyWarcScrapeIter::next)
      .def("__enter__", &PyWarcScrapeIter::enter, py::return_value_policy::reference_internal)
      .def("__exit__", &PyWarcScrapeIter::exit, py::arg("exc_type"),
           py::arg("exc_val"), py::arg("exc_tb"))
      .def("close", &PyWarcScrapeIter::close);

  m.def(
      "scrape_warc",
      [](const py::object &path_or_bytes, const py::object &scraper,
         bool from_bytes, const std::string &warc_types,
         const std::string &status_codes, const std::string &content_types,
         const std::string &url_prefix, const std::string &host,
         size_t max_records, size_t max_record_bytes, bool strict,
         bool include_metadata) {
        return std::make_unique<PyWarcScrapeIter>(
            path_or_bytes, scraper, from_bytes, warc_types, status_codes,
            content_types, url_prefix, host, max_records, max_record_bytes,
            strict, include_metadata);
      },
      py::arg("path_or_bytes"), py::arg("scraper"),
      py::arg("from_bytes") = false,
      py::arg("warc_types") = "response,resource",
      py::arg("status_codes") = "2xx",
      py::arg("content_types") =
          "text/html,application/xhtml+xml,application/xml,text/xml",
      py::arg("url_prefix") = "", py::arg("host") = "",
      py::arg("max_records") = 0,
      py::arg("max_record_bytes") = 64ULL * 1024ULL * 1024ULL,
      py::arg("strict") = false, py::arg("include_metadata") = true);
#endif
}
