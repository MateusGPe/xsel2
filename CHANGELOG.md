# Changelog

All notable changes to `xsel2` are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.8.1] - 2026-12-07

### Added

- **Inline CLI DSL Evaluation (`-e` / `--eval`)**: Run inline `xsel2` DSL strings directly from the command line without a `.dsl` file (`xsel2 -e 'p = Scraper() | $("h1") { text -> "title" }' --html ...`), also supported in `xsel2-dbg` and the WASM Playground CLI.
- **`xsel_debug` Sub-Pack (`XSEL_ENABLE_DEBUG_TRACE=ON`)**:
  - **`xsel2-dbg` CLI**: Step execution tracer and interactive debugger (`--step-trace`, `--step-trace-file`, `--step-debug`, `--break <line|step|label>`) with `n`/`s`/`c`/`p`/`bt`/`q` commands.
  - **Debug DSL Steps**: `trace`, `trace_on`, `trace_off`, `inspect_node`, `dump_slots`, `snapshot`, `diff`, `breakpoint`, `assert_not_empty`, `assert_match`, `assert_key`, and enhanced `debug(..., print_slots, print_loc)` (with portable no-op fallbacks when `XSEL_ENABLE_DEBUG_TRACE=OFF`).
  - **Python `_scraperpy_debug` & Typing**: Added `scraperpy.DebugSession`, `scraperpy.HAS_DEBUG_TRACE`, `scraperpy-stubs/_scraperpy_debug.pyi`, `SKBUILD` install rules, and `packages/xsel_debug/**` in `sdist.include`.
  - **WASM Playground Step Trace UI**: Hierarchical step-execution trace viewer with color-coded kind badges, diff chips, and Expand/Collapse controls.
- **Fluent Python Block Contexts**: Added context-manager (`with`) and callback support for `tee`, `each`, `when_exists`, `unless_exists`, `when_match`, `finalize`, and `use` in `scraperpy` and `scraperpy-stubs/_scraperpy.pyi`.

## [0.8.0] - 2026-12-06

`0.8.0` is a minor feature and compatibility release superseding the `0.7.1rc1` pre-release. It introduces the dual `Lexbor` / `libxml2` DOM backend, an embedded QuickJS runtime, ~30 new pipeline steps, and several breaking packaging and low-level C++ API changes relative to `0.7.0` and `0.7.1rc1`.

### Breaking Changes & Migration Guide (from `0.7.0` and `0.7.1rc1`)

1. **Python 3.9 support dropped (`requires-python >= 3.10`)**
   - `cp39-*` wheels are no longer built or published.
   - **Migration:** Upgrade to Python 3.10–3.14, or pin `xsel2==0.7.0` on Python 3.9.

2. **`xsel2` PyPI package defaults to `Lexbor`; `xsel2-xml` added for `libxml2`**
   - `pip install xsel2` now builds with `LXML2_QUERY_BACKEND=LEXBOR` (`HTML5=OFF`, `XSEL_USE_QUICKJS=ON`, `LXML2_QUERY_CSS_RE2=ON`).
   - **Behavioral differences vs `libxml2`:**
     - `Lexbor` uses an HTML5 tree builder (e.g., nested `<form>` start tags are ignored, which can change extracted form fields).
     - `xpath()` routes through the XPath 3.1 engine instead of `libxml2` XPath 1.0.
     - Strict XML parsing and `namespace::*` axis queries require `libxml2`.
   - **Migration:** If you rely on `libxml2` XML parsing or XPath 1.0 behavior, install `pip install xsel2-xml` instead (it still imports as `scraperpy`, with `scraperpy.DOM_BACKEND == "libxml2"`). Note that building from source with CMake still defaults to `LXML2_QUERY_BACKEND=LIBXML2`.

3. **CLI release binary variants renamed**
   - Pre-built GitHub release archives were renamed from `default` and `lexbor-html5` (or `full` in `0.7.1rc1`) to **`lite`**, **`lexbor`**, and **`full`**.
   - **Migration:** Update any CI or download scripts that fetch release binaries by variant name.

4. **Low-level C++ DOM headers migrated off raw `libxml2` types**
   - `xmlNodePtr` signatures and `libxml2` helpers (`XmlCharDeleter`, `xml_char_to_string`, `find_first_match(xmlNodePtr, ...)`, `build_link_discovery(xmlNodePtr, ...)`, `Document::getRoot()`) were replaced with backend-agnostic `lxq::NativeNodePtr`, `lxq::NodeType`, `lxq::dom::*`, and `Document::getNativeRoot()`.
   - `split_ws_tokens()` and `trim_ws_sv()` in `src/common/string_utils.hpp` now delete rvalue `std::string` overloads at compile time to prevent dangling `std::string_view`s (introduced in `0.7.1rc1`).
   - **Migration:** High-level `scraper::ScraperBuilder` and `DslParser` consumers are unaffected. Direct callers of low-level step/XML helpers should migrate to `lxq::NativeNodePtr` / `Document::getNativeRoot()` and bind temporary strings to local `std::string` variables before calling `split_ws_tokens` or `trim_ws_sv`.

5. **Stricter DSL validation, parser budgets, and Python integer overflow**
   - `finalize` and multi-extractor `include` are now rejected inside `{ ... }` and `pipe` blocks instead of misbehaving silently.
   - DSL string interpolation length, recursion depth, and total extractor/step counts are bounded.
   - Python integers outside the signed/unsigned 64-bit range now raise `OverflowError` (`std::overflow_error`) when converted to JSON.

### Added

- **Dual DOM Backend (`LXML2_QUERY_BACKEND=LIBXML2|LEXBOR`)**: Full `Lexbor` HTML5 DOM backend support alongside `libxml2`, plus a self-contained RFC 3986 URI parser/resolver (`src/common/uri_utils.hpp`).
- **Embedded QuickJS Runtime (`XSEL_USE_QUICKJS=ON`)**: `exec_scripts`, `eval_js`, `set_js_timeout_ms`, `set_js_memory_limit`, `set_js_url`, `set_js_browser_shims`, `js_mock`, `js_mock_fn`, `js_mock_fetch`, `js_spy`, and `js_debug`, with live DOM tree integration and CLI flags (`--js-debug`, `--js-trace-file`, `--js-mock`, `--js-timeout-ms`, `--js-memory-mb`, `--js-url`, `--js-strict-missing`, `--js-auto-stub-missing`).
- **~30 New Pipeline Steps & Transforms**:
  - DOM traversal & structure: `closest`, `parent`, `siblings`, `lists`, `headings`.
  - Text, regex & encoding: `filter_all`, `regex_split`, `regex_count`, `truncate`, `strip_control_chars`, `hex_encode`, `hex_decode`, `hmac_sha256`.
  - URL & query manipulation: `url_decode`, `url_encode`, `set_query_param`, `merge_query_params`, `normalize_url`.
  - JSON & data shaping: `unflatten_keys`, `json_pointer`, `json_merge_patch`, `json_patch`, `group_by`.
  - Parsing & formatting: `format_date`, `parse_price`, `parse_bytes`, `format_phone`, `extract_phones` (with optional `libphonenumber` backend), and `si` suffix support in `parse_number`.
- **Observability & Error Handling**: `ErrorPolicy` (`LogAndContinue`, `ThrowOnError`, `CollectErrors`), `ExtractionMetrics` (`metrics()`, `reset_metrics()`, CLI `--metrics` / `--metrics-file`), and `strict_js` / `max_scan_bytes` / `max_digger_tokens` guardrails.
- **Python Introspection & Typing**: Added `scraperpy.DOM_BACKEND` (`"lexbor"` | `"libxml2"`) and `scraperpy.HAS_QUICKJS` (`bool`), updated `scraperpy-stubs/_scraperpy.pyi`, and released the GIL across C++/I/O bindings.

## [0.7.0] - 2026-11-28

Baseline release prior to `0.8.0` (`libxml2` DOM backend, Python 3.9+, `xsel2` CLI & `scraperpy` bindings, `digger`, `xsel_query`, and WASM playground).
