#include "python/json_py_bridge.hpp"
#include "xsel_debug/debug_steps.hpp"
#include "xsel_debug/step_trace.hpp"
#include <mutex>
#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <stdexcept>

namespace py = pybind11;

namespace {

class PyBreakpointHook final : public xsel_debug::StepDebugHook {
public:
  explicit PyBreakpointHook(py::function fn) : fn_(std::move(fn)) {}

  xsel_debug::BreakpointAction
  on_break(const xsel_debug::StepBreakpointView &view) override {
    py::gil_scoped_acquire gil;
    py::dict d;
    d["name"] = view.name;
    d["loc"] = xsel::python::json_to_python(view.loc.to_json());
    d["node"] = xsel::python::json_to_python(view.node.to_json());
    d["values"] = view.values ? *view.values : std::vector<std::string>{};
    d["dict"] = view.dict ? xsel::python::json_to_python(*view.dict)
                          : py::none();
    py::dict slots_dict;
    if (view.slots) {
      for (const auto &[k, v] : *view.slots) {
        slots_dict[py::str(k)] = v;
      }
    }
    d["slots"] = std::move(slots_dict);
    d["call_stack"] = view.call_stack;

    py::object res = fn_(d);
    if (res.is_none()) {
      return xsel_debug::BreakpointAction::Continue;
    }
    const std::string act = res.cast<std::string>();
    if (act == "next" || act == "step_next") {
      return xsel_debug::BreakpointAction::StepNext;
    }
    if (act == "into" || act == "step_into") {
      return xsel_debug::BreakpointAction::StepInto;
    }
    if (act == "abort") {
      return xsel_debug::BreakpointAction::Abort;
    }
    return xsel_debug::BreakpointAction::Continue;
  }

private:
  py::function fn_;
};

class PyDebugSession {
public:
  PyDebugSession() { xsel_debug::register_debug_dsl_steps(); }

  void set_config(bool enabled, bool capture_values_diff,
                  bool capture_dict_diff, bool capture_slots_diff,
                  bool capture_node_summary, bool capture_timings,
                  bool step_by_step, bool break_on_error, size_t max_nodes) {
    xsel_debug::StepDebugConfig cfg;
    cfg.enabled = enabled;
    cfg.capture_values_diff = capture_values_diff;
    cfg.capture_dict_diff = capture_dict_diff;
    cfg.capture_slots_diff = capture_slots_diff;
    cfg.capture_node_summary = capture_node_summary;
    cfg.capture_timings = capture_timings;
    cfg.step_by_step = step_by_step;
    cfg.break_on_error = break_on_error;
    cfg.max_nodes = max_nodes;
    py::gil_scoped_release release;
    std::lock_guard<std::recursive_mutex> lk(mu_);
    session_.set_config(cfg);
  }

  void set_breakpoint_handler(py::function fn) {
    auto hook = std::make_shared<PyBreakpointHook>(std::move(fn));
    py::gil_scoped_release release;
    std::lock_guard<std::recursive_mutex> lk(mu_);
    session_.set_hook(std::move(hook));
  }

  py::object run_dsl(const std::string &dsl, const std::string &html,
                     const std::string &scraper_name) {
    xsel_debug::DslDebugParser parser;
    auto parsed = parser.parse(dsl, "<python>");
    if (parsed.scrapers.empty()) {
      throw std::runtime_error("No scrapers found in DSL");
    }
    if (scraper_name.empty() && parsed.scrapers.size() > 1) {
      throw std::runtime_error(
          "Multiple scrapers found in DSL; specify scraper_name");
    }
    auto it = scraper_name.empty() ? parsed.scrapers.begin()
                                   : parsed.scrapers.find(scraper_name);
    if (it == parsed.scrapers.end()) {
      throw std::runtime_error("Scraper not found: " + scraper_name);
    }
    scraper::Scraper &sc = it->second;

    Document doc;
    if (!doc.parseMemory(html)) {
      throw std::runtime_error("Failed to parse HTML");
    }
    jsoncons::json out = jsoncons::json::object();
    {
      py::gil_scoped_release release;
      std::lock_guard<std::recursive_mutex> lk(mu_);
      xsel_debug::ScraperInstrumenter::instrument(sc, session_, &parsed.loc_map);
      session_.run(sc, doc, out, it->first);
    }
    return xsel::python::json_to_python(out);
  }

  py::object report() const {
    jsoncons::json rep;
    {
      py::gil_scoped_release release;
      std::lock_guard<std::recursive_mutex> lk(mu_);
      rep = session_.report().to_json();
    }
    return xsel::python::json_to_python(rep);
  }

  std::string pretty_text() const {
    py::gil_scoped_release release;
    std::lock_guard<std::recursive_mutex> lk(mu_);
    return session_.report().to_pretty_text();
  }

private:
  mutable std::recursive_mutex mu_;
  xsel_debug::StepDebugSession session_;
};

} // namespace

PYBIND11_MODULE(_scraperpy_debug, m) {
  m.doc() = "xsel2 DSL & step execution debugger";

  py::class_<PyDebugSession>(m, "DebugSession")
      .def(py::init<>())
      .def("set_config", &PyDebugSession::set_config,
           py::arg("enabled") = true, py::arg("capture_values_diff") = true,
           py::arg("capture_dict_diff") = true,
           py::arg("capture_slots_diff") = true,
           py::arg("capture_node_summary") = true,
           py::arg("capture_timings") = true, py::arg("step_by_step") = false,
           py::arg("break_on_error") = false, py::arg("max_nodes") = 16384)
      .def("set_breakpoint_handler", &PyDebugSession::set_breakpoint_handler,
           py::arg("handler"))
      .def("run_dsl", &PyDebugSession::run_dsl, py::arg("dsl"), py::arg("html"),
           py::arg("scraper_name") = "")
      .def("report", &PyDebugSession::report)
      .def("pretty_text", &PyDebugSession::pretty_text);
}
