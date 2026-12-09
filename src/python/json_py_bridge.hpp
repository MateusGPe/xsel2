#pragma once

#include "common/json_utils.hpp"
#include <cstdint>
#include <jsoncons/json.hpp>
#include <pybind11/pybind11.h>
#include <stdexcept>
#include <string>

namespace py = pybind11;

namespace xsel::python {

[[nodiscard]] inline py::object json_to_python(const jsoncons::json &val,
                                               int depth = 0) {
  if (depth > xsel::common::MAX_JSON_DEPTH) {
    throw std::runtime_error(
        "Maximum JSON depth exceeded in json_to_python");
  }

  if (val.is_null()) {
    return py::none();
  }
  if (val.is_bool()) {
    return py::bool_(val.as<bool>());
  }
  if (val.is_int64()) {
    return py::int_(val.as<int64_t>());
  }
  if (val.is_uint64()) {
    return py::int_(val.as<uint64_t>());
  }
  if (val.is_double()) {
    return py::float_(val.as<double>());
  }
  if (val.is_string()) {
    const auto sv = val.as_string_view();
    return py::str(sv.data(), sv.size());
  }
  if (val.is_array()) {
    py::list list(val.size());
    py::ssize_t idx = 0;
    for (const auto &el : val.array_range()) {
      list[idx++] = json_to_python(el, depth + 1);
    }
    return list;
  }
  if (val.is_object()) {
    py::dict dict;
    for (const auto &kv : val.object_range()) {
      const auto k = kv.key();
      dict[py::str(k.data(), k.size())] = json_to_python(kv.value(), depth + 1);
    }
    return dict;
  }
  return py::none();
}

[[nodiscard]] inline jsoncons::json python_to_json(const py::handle &obj,
                                                   int depth = 0) {
  if (depth > xsel::common::MAX_JSON_DEPTH) {
    throw std::runtime_error(
        "Maximum JSON depth exceeded in python_to_json");
  }

  if (obj.is_none()) {
    return jsoncons::json::null();
  }
  // Check bool BEFORE int, because Python's bool is a subclass of int.
  if (py::isinstance<py::bool_>(obj)) {
    return jsoncons::json(obj.cast<bool>());
  }
  if (py::isinstance<py::int_>(obj)) {
    int overflow = 0;
    const long long sv = PyLong_AsLongLongAndOverflow(obj.ptr(), &overflow);
    if (overflow == 0 && !PyErr_Occurred()) {
      return jsoncons::json(static_cast<int64_t>(sv));
    }
    if (overflow > 0) {
      PyErr_Clear();
      const unsigned long long uv = PyLong_AsUnsignedLongLong(obj.ptr());
      if (!PyErr_Occurred()) {
        return jsoncons::json(static_cast<uint64_t>(uv));
      }
    }
    PyErr_Clear();
    throw std::overflow_error("Python integer out of 64-bit range");
  }
  if (py::isinstance<py::float_>(obj)) {
    const double d = PyFloat_AsDouble(obj.ptr());
    if (d == -1.0 && PyErr_Occurred()) {
      throw py::error_already_set();
    }
    return jsoncons::json(d);
  }
  if (py::isinstance<py::str>(obj)) {
    Py_ssize_t sz = 0;
    const char *p = PyUnicode_AsUTF8AndSize(obj.ptr(), &sz);
    if (p == nullptr) {
      throw py::error_already_set();
    }
    return jsoncons::json(std::string_view(p, static_cast<size_t>(sz)));
  }
  if (py::isinstance<py::list>(obj) || py::isinstance<py::tuple>(obj)) {
    jsoncons::json arr = jsoncons::json::array();
    arr.reserve(py::len(obj));
    for (const auto &item : obj) {
      arr.push_back(python_to_json(item, depth + 1));
    }
    return arr;
  }
  if (py::isinstance<py::dict>(obj)) {
    jsoncons::json out = jsoncons::json::object();
    for (const auto &item : py::reinterpret_borrow<py::dict>(obj)) {
      if (PyUnicode_Check(item.first.ptr())) {
        Py_ssize_t sz = 0;
        const char *p = PyUnicode_AsUTF8AndSize(item.first.ptr(), &sz);
        if (p == nullptr) {
          throw py::error_already_set();
        }
        out.insert_or_assign(std::string_view(p, static_cast<size_t>(sz)),
                             python_to_json(item.second, depth + 1));
      } else {
        out.insert_or_assign(py::str(item.first).cast<std::string>(),
                             python_to_json(item.second, depth + 1));
      }
    }
    return out;
  }
  throw std::runtime_error(
      "Unsupported Python type for conversion to jsoncons::json: " +
      std::string(py::str(py::type::of(obj))));
}

} // namespace xsel::python
