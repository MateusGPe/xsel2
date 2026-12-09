#include "scraper/extractor.hpp"
#include "scraper/merge.hpp"
#ifdef XSEL_ENABLE_DEBUG_TRACE
#include <chrono>
#endif
#include <exception>
#include <utility>

namespace scraper {

namespace {

std::string format_extractor_error(std::string_view err_prefix,
                                   std::string_view name,
                                   const std::exception &e) {
  const std::string_view what = e.what();
  std::string out;
  out.reserve(err_prefix.size() + name.size() + what.size() + 24);
  if (!err_prefix.empty()) {
    out.push_back('[');
    out.append(err_prefix);
    out.append("] ");
  }
  out.append("Extractor error");
  if (!name.empty()) {
    out.append(" (");
    out.append(name);
    out.push_back(')');
  }
  out.append(": ");
  out.append(what);
  return out;
}

} // namespace

void handle_step_error(const std::exception &e, std::string_view err_prefix,
                       std::string_view name, std::ostream &stream,
                       const ExtractionOptions &opts) {
  if (opts.metrics != nullptr) {
    ++opts.metrics->step_errors;
  }
  switch (opts.error_policy) {
  case ErrorPolicy::ThrowOnError:
    throw;
  case ErrorPolicy::CollectErrors:
    if (opts.errors != nullptr) {
      opts.errors->push_back(format_extractor_error(err_prefix, name, e));
    }
    break;
  case ErrorPolicy::LogAndContinue:
    stream << format_extractor_error(err_prefix, name, e) << '\n';
    break;
  }
}

void Extractor::append_step(std::shared_ptr<Step> step) {
  if (!step) {
    return;
  }
  steps_.push_back(std::move(step));
}

void Extractor::extract(QueryResult &selection, jsoncons::json &dest,
                        std::string_view err_prefix, std::ostream &stream) {
  extract(selection, dest, err_prefix, stream, ExtractionOptions{});
}

void Extractor::extract(QueryResult &selection, jsoncons::json &dest,
                        std::string_view err_prefix, std::ostream &stream,
                        const ExtractionOptions &opts) {
  QueryResult found;
  QueryResult *sel_ptr = &selection;

  if (selector_ != nullptr) {
    if (opts.metrics != nullptr) {
      ++opts.metrics->selector_attempts;
    }
    found = selection.Find(selector_);
    if (found.size() == 0) {
      if (opts.metrics != nullptr) {
        ++opts.metrics->selector_misses;
      }
#ifdef XSEL_ENABLE_DEBUG_TRACE
      if (opts.step_observer != nullptr) {
        void *ext_tok = opts.step_observer->on_extractor_enter(name_, 0);
        opts.step_observer->on_extractor_exit(ext_tok, 0);
      }
#endif
      return;
    }
    sel_ptr = &found;
  }

#ifdef XSEL_ENABLE_DEBUG_TRACE
  using TraceClock = std::chrono::steady_clock;
  void *ext_tok = nullptr;
  TraceClock::time_point ext_t0;
  if (opts.step_observer != nullptr) {
    ext_tok = opts.step_observer->on_extractor_enter(name_, sel_ptr->size());
    ext_t0 = TraceClock::now();
  }
#endif

  ExecutionContext ctx = opts.make_context(&stream);
  std::vector<std::string> values;
#ifdef XSEL_ENABLE_DEBUG_TRACE
  const bool multi_match = sel_ptr->size() > 1;
  size_t match_idx = 0;
#endif

  for (const auto &sel_node : *sel_ptr) {
#ifdef XSEL_ENABLE_DEBUG_TRACE
    void *node_tok = nullptr;
    TraceClock::time_point node_t0;
    if (opts.step_observer != nullptr && multi_match) {
      node_tok = opts.step_observer->on_node_enter(match_idx, sel_node);
      node_t0 = TraceClock::now();
    }
    ++match_idx;
#endif

    jsoncons::json item = jsoncons::json::null();
    values.clear();
    ctx.slots.clear();
    ctx.skip_item = false;
    ctx.abort_scraper = false;

    for (const auto &step : steps_) {
      try {
        step->apply(sel_node, values, item, ctx);
      } catch (const std::exception &e) {
        handle_step_error(e, err_prefix, name_, stream, opts);
        values.clear();
      }
      if (ctx.abort_scraper) {
        if (opts.aborted != nullptr) {
          *opts.aborted = true;
        }
        break;
      }
      if (ctx.skip_item) {
        break;
      }
    }

    if (!ctx.skip_item) {
      merge_item_at_path(dest, name_segments_, std::move(item));
    }
#ifdef XSEL_ENABLE_DEBUG_TRACE
    if (opts.step_observer != nullptr && multi_match) {
      const auto node_dur = static_cast<uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(
              TraceClock::now() - node_t0)
              .count());
      opts.step_observer->on_node_exit(node_tok, node_dur, ctx.skip_item,
                                       ctx.abort_scraper);
    }
#endif
    if (ctx.abort_scraper) {
#ifdef XSEL_ENABLE_DEBUG_TRACE
      if (opts.step_observer != nullptr) {
        const auto ext_dur = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                TraceClock::now() - ext_t0)
                .count());
        opts.step_observer->on_extractor_exit(ext_tok, ext_dur);
      }
#endif
      return;
    }
  }

#ifdef XSEL_ENABLE_DEBUG_TRACE
  if (opts.step_observer != nullptr) {
    const auto ext_dur = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            TraceClock::now() - ext_t0)
            .count());
    opts.step_observer->on_extractor_exit(ext_tok, ext_dur);
  }
#endif
}

} // namespace scraper
