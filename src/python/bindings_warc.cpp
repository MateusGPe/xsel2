#include "python/bindings_internal.hpp"
#ifdef XSEL_USE_WARC
#include "warc/byte_source.hpp"
#include "warc/warc_pipeline.hpp"
#include "warc/warc_reader.hpp"
#include "warc/warc_record.hpp"
#include "warc/warc_writer.hpp"
#include <pybind11/stl.h>

namespace xsel::python {

namespace {

py::dict header_map_to_py_dict(const xsel::warc::HeaderMap &headers) {
  py::dict d;
  for (const auto &[k, v] : headers) {
    d[py::str(k)] = py::str(v);
  }
  return d;
}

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
  std::string path;
  if (py::isinstance<py::str>(path_or_bytes)) {
    path = path_or_bytes.cast<std::string>();
  } else if (py::hasattr(path_or_bytes, "__fspath__")) {
    path = py::module_::import("os").attr("fspath")(path_or_bytes).cast<std::string>();
  } else {
    throw py::type_error("WarcReader path must be str or os.PathLike");
  }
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
    std::optional<xsel::warc::WaczMetadata> meta;
    {
      py::gil_scoped_release release;
      meta = reader_->wacz_metadata();
    }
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
    py::gil_scoped_release release;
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
      if (!py::isinstance<py::str>(item.first) ||
          !py::isinstance<py::str>(item.second)) {
        throw py::type_error("HTTP header keys and values must be strings");
      }
      hdrs.insert_or_assign(item.first.cast<std::string>(),
                            item.second.cast<std::string>());
    }
    std::string raw = body;
    py::gil_scoped_release release;
    writer_->write_response(url, status, reason, hdrs, raw, date);
  }

  void flush() {
    if (writer_) {
      py::gil_scoped_release release;
      writer_->flush();
    }
  }

  void close() {
    if (writer_) {
      py::gil_scoped_release release;
      writer_->close();
      writer_.reset();
    }
  }

private:
  std::unique_ptr<xsel::warc::WarcWriter> writer_;
};

} // namespace

void register_warc_bindings(py::module_ &m) {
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
      .def_property_readonly(
          "warc_headers",
          [](const xsel::warc::WarcRecord &r) {
            return header_map_to_py_dict(r.warc_headers);
          })
      .def_property_readonly(
          "http_headers",
          [](const xsel::warc::WarcRecord &r) {
            return header_map_to_py_dict(r.http_headers);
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

}

} // namespace xsel::python
#endif // XSEL_USE_WARC
