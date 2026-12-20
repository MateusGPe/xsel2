# Changelog

All notable changes to `xsel2` are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.8.3] - 2026-12-20

`0.8.3` is a cumulative release over `v0.8.1` (superseding the untagged `0.8.2` / `0.8.2rc1` changes). It integrates [Eidos](https://mateusgpe.github.io/eidos/), migrates the WASM Browser DOM build to `lxml2-query`'s native `BROWSER` backend, adds release packaging scripts and sanitizer/fuzzing/coverage infrastructure, updates core dependencies, and fixes multiple edge-case and strict UBSan bugs.

### Added

- **[Eidos](https://mateusgpe.github.io/eidos/) Integration (`XSEL_USE_EIDOS=ON`)**:
  - Added CPM integration for `MateusGPe/eidos` (`v0.1.2`; `XSEL_USE_EIDOS=ON` by default, forced `OFF` under `XSEL_USE_BROWSER_DOM`, and disabled in `lite` / `lite-release` presets and CI `lite` builds).
  - Added `eidos_fit`, `eidos_extract`, and `eidos_distill` pipeline steps across C++ (`ScraperBuilder::EidosFit`, `EidosExtract`, `EidosDistill`), the `xsel2` DSL, `scraperpy` Python bindings + stubs (`HAS_EIDOS`), and CLI (`--strict-eidos`, `--eidos-context`).
  - Added 10 `eidos_*` counters to `ExtractionMetrics` (`eidos_fit_attempts`, `eidos_fit_failures`, `eidos_extract_attempts`, `eidos_distill_attempts`, `eidos_gate_failures`, `eidos_container_misses`, `eidos_simhash_drifts`, `eidos_slot_fill_failures`, `eidos_slot_type_drifts`, `eidos_cardinality_drops`) and `set_strict_eidos` / `--strict-eidos` Exam Gate routing through `ErrorPolicy`.
  - Added `docs/eidos.md` / `docs-site` Eidos guide and announcement banner linking to [mateusgpe.github.io/eidos](https://mateusgpe.github.io/eidos/).
- **Release Packaging Scripts**: Added `scripts/pack_release.py` and `scripts/pack_wasm.sh` for packaging CLI, Python, WASM, and browser extension release artifacts.
- **Sanitizers, Fuzzing & Coverage Suite**:
  - Added eidos-style sanitizer build modes, code coverage configuration, fuzzing harness, and hardening tests (`tests/fuzz/`, `tests/test_adversarial.cpp`, `tests/test_raii_multithread.cpp`).
  - Expanded `tests/fuzz/dicts/json_query.dict` with JSON Schema keywords, JMESPath function names (`ends_with`, `abs`, `to_number`), and UTF-8 BOM.
  - Added headless Chrome TDD suite (`tests/browser_dom/test_browser_dom.mjs`) and Browser DOM benchmark (`scripts/benchmark_browser_dom.mjs`).
  - Added `cmake/ubsan_strict_ignorelist.txt` for Clang strict UBSan builds and `xsel_get_sanitizer_python_preload` in `cmake/PythonTestEnv.cmake` to preload TSan/UBSan runtimes into Python only.
- **Browser DOM Attach Options & Handle Reuse**:
  - Exposed opt-in `BrowserAttachOptions` filters (`skipScriptStyle`, `skipSvg`, `skipWhitespaceText`) and `DomHandle` methods (`attachWithOptions`, `isStale`, `sync`, `syncIfStale`, `autoSync`) across C++ Embind and `packages/browser-extension/src/xsel2_sdk.js`.
  - Added `DomHandle` overloads and `attachOptions` support for `runSelector`, `runPipeline`, and `runDslTrace`.
- **Documentation**: Documented sanitizers, fuzzing, and code coverage features and options in `README.md`, `docs/`, and `docs-site/`.

### Changed

- **Browser DOM WASM Backend Migration**: Replaced the custom `src/browser_dom/` shim with `lxml2-query`'s `BROWSER` backend (`LXML2_QUERY_BACKEND=BROWSER`, `XSEL_USE_XPATH3=ON`), removing custom `document.evaluate` paths in `xpath_steps.cpp` and enabling C++ XPath 3.1/1.0, flat-buffer snapshot arena queries, auto-sync, and live state pseudo-classes.
- **Browser DOM Performance & Extension Caching**:
  - Used `Document::root()` in `Scraper::scrape_document()` so `autoSync` runs consistently across backends.
  - Refactored `wasm_browser_dom_entry.cpp` with a shared `run_with_envelope()` helper and disabled `MutationObserver`/`autoSync` on ephemeral one-shot calls.
  - Cached a lazy page-level `DomHandle` in `packages/browser-extension/src/content.js` with `rootSelector` scoping, `RESET_DOM`, and `pagehide` cleanup.
- **Dependency Updates & Modular Patching**:
  - Updated `lxml2_query` to `v0.3.1` and `eidos` to `v0.1.2`.
  - Pinned `jsoncons` to commit `a0fa13347bbaae58665d02161fce9b00c25194a3` (after updating from `v1.0.0` → `v1.10.0`) and extracted its patch logic into `cmake/PatchJsoncons.cmake`.
- **Version Bump**: Updated version to `0.8.3` across CMake, Python, `uv.lock`, `docs-site`, and banner assets.

### Fixed

- **Core & WARC Edge Cases**:
  - `common/file_utils`: Reject directories with `std::runtime_error` before seeking, restrict the `seekg`/`tellg` pre-sizing fast path to regular files, and remove redundant `seekg(0, beg)` in the non-seekable fallback so FIFOs do not return empty.
  - `common/json_utils`: Fixed `next_unique_key` to use a sequential scan so gaps (erased intermediate keys) always return the first unused suffix.
  - `warc/zstd_stream`: Report `stream_ended()` as `true` for moved-from `ZstdDecompressor` instances.
  - `scraper/steps/xml_helpers.hpp`: Cast `char` to `unsigned char` before `std::isspace` in `has_non_whitespace`.
  - Fixed sign-conversion warnings in `src/common/uri_utils.hpp`, `src/scraper/steps/text_steps.cpp`, and `tests/warc/test_wacz_reader.cpp`.
- **`jsoncons` Fuzzing & Strict UBSan Fixes** (`cmake/PatchJsoncons.cmake`):
  - Fixed infinite loops in `jmespath.hpp` (`expr_state::function_expression` and `expr_state::multi_select_hash`) and empty-stack access / heap-buffer-overflow in `expr_state::rhs_expression` on unmatched `)`.
  - Guarded `jsonpath/token_evaluator.hpp` unary `-`, `+`, `-`, `*`, `/`, and `%` against `INT64_MIN` UB, signed overflow, and division/modulo by zero.
  - Handled scalar `unsigned __int128` `max()` in `more_type_traits.hpp` under strict ISO C++20 on Clang.
  - Patched `jmespath`/`jsonpath` `MyHash` to avoid implicit sign-conversion UB.
- **Build & Test Fixes**:
  - Moved `dom_mut.cpp` under `if(XSEL_USE_QUICKJS)` in `src/CMakeLists.txt` and excluded `test_dom_mut.cpp` when `XSEL_USE_QUICKJS` is `OFF`.
  - Guarded QuickJS-dependent assertions in `tests/dsl/test_dsl_steps_and_tiers.cpp` behind `XSEL_USE_QUICKJS` for `lite` builds.

## [0.8.1] - 2026-12-12

### Added

- **Inline CLI DSL Evaluation (`-e` / `--eval`)**: Run inline `xsel2` DSL strings directly from the command line without a `.dsl` file (`xsel2 -e 'p = Scraper() | $("h1") { text -> "title" }' --html ...`), also supported in `xsel2-dbg` and the WASM Playground CLI.
- **`xsel_debug` Sub-Pack (`XSEL_ENABLE_DEBUG_TRACE=ON`)**:
  - **`xsel2-dbg` CLI**: Step execution tracer and interactive debugger (`--step-trace`, `--step-trace-file`, `--step-debug`, `--break <line|step|label>`) with `n`/`s`/`c`/`p`/`bt`/`q` commands.
  - **Debug DSL Steps**: `trace`, `trace_on`, `trace_off`, `inspect_node`, `dump_slots`, `snapshot`, `diff`, `breakpoint`, `assert_not_empty`, `assert_match`, `assert_key`, and enhanced `debug(..., print_slots, print_loc)` (with portable no-op fallbacks when `XSEL_ENABLE_DEBUG_TRACE=OFF`).
  - **Python `_scraperpy_debug` & Typing**: Added `scraperpy.DebugSession`, `scraperpy.HAS_DEBUG_TRACE`, `scraperpy-stubs/_scraperpy_debug.pyi`, `SKBUILD` install rules, and `packages/xsel_debug/**` in `sdist.include`.
  - **WASM Playground Step Trace UI**: Hierarchical step-execution trace viewer with color-coded kind badges, diff chips, and Expand/Collapse controls.
- **Fluent Python Block Contexts**: Added context-manager (`with`) and callback support for `tee`, `each`, `when_exists`, `unless_exists`, `when_match`, `finalize`, and `use` in `scraperpy` and `scraperpy-stubs/_scraperpy.pyi`.
- **Browser DOM WASM Backend & MV3 Extension (`XSEL_USE_BROWSER_DOM=ON`)**:
  - Added the `browser_dom` adapter (`Document`, `Node`, `QueryResult`, `Selector`, `browser_dom_bridge`) and `BrowserJsSession` (with CSP-safe `@cb:<name>` host callback dispatch) to run `xsel2` directly against the live browser DOM and JS engine.
  - Split WASM entrypoints into `wasm_playground_entry.cpp` (HTML-string/CLI playground) and `wasm_browser_dom_entry.cpp` (live DOM `DomHandle`, `Scraper` builder, `apply_step`, `run_pipeline`, `list_steps`), plus `list_dsl_methods()` and `list_dsl_aliases()` in `step_registry`.
  - Scaffolded the MV3 browser extension in `packages/browser-extension/` with Proxy-based `xsel2_sdk.js` and `scripts/build_wasm_browser_dom.sh`.
- **WARC Packing, `.warc.zst`, and `.wacz` Bundle Support**:
  - Added `StreamDecompressor` / `StreamCompressor` codecs with magic-byte auto-detection in `BufferedStream`, plus `ZstdDecompressor` supporting multi-frame `.warc.zst` streams and embedded skippable dictionary frames.
  - Added `WarcWriter` / `GzipCompressor` for creating `.warc` and multi-member `.warc.gz` archives from records, local paths, or NDJSON manifests, exposed via CLI (`--pack-warc`, `--pack-inputs`, `--pack-ndjson`, `--pack-base-url`, `--pack-gzip`) and Python (`scraperpy.WarcWriter`).
  - Added `WaczArchive` (via `miniz`) for transparent streaming of `.wacz` bundles and `datapackage.json` metadata in `WarcReader` and `scraperpy.wacz_metadata`.
- **QuickJS Needed-Mock Detection & Shim State Recovery**:
  - Added `JsNeededMockRecord`, `JsDebugReport::needed_mocks`, and `JsDebugConfig::detect_mocks()` to capture missing property/method accesses, unmocked `fetch()` URLs, storage/cookie/`matchMedia` misses, and uncaught `ReferenceError`/`TypeError` exceptions with deduplicated DSL/Python/CLI mock suggestions.
  - Added `JsShimState` and an extensible shim state registry (`ctx.registerStateProvider` / `ctx.reportNeededMock`) to recover `localStorage`, `sessionStorage`, cookies, `location`, `history`, `fetch` requests, `sendBeacon` payloads, `performance` entries, and new `window` globals across C++, DSL (`js_shim_state`), Python (`js_shim_state`, `js_needed_mocks`, `detect_mocks`), and CLI (`--js-detect-mocks`, `--js-shim-state`, `--js-state-file`).
- **Full Unicode Case Folding in Fuzzy Matching**: Replaced ASCII-only folding in `xsel::common::decode_codepoints` with `utf8proc` Unicode case folding and NFC composition (`UTF8PROC_CASEFOLD | UTF8PROC_COMPOSE`) when `case_sensitive=false`.

### Changed

- **Modular CMake & Source Layout**: Split the monolithic root `CMakeLists.txt` into `cmake/` modules (`Options.cmake`, `CompilerFlags.cmake`, `Dependencies.cmake`, `PythonTestEnv.cmake`) plus `src/CMakeLists.txt` and `tests/CMakeLists.txt`, and decomposed large source files across `step_registry`, `python` bindings, `steps`, `cli`, and `js/shims`.
- **Thread-Safe External Step Registry & Lifetime Hardening**: Synchronized the external DSL step registry with `std::shared_mutex`, held `ScraperPy` and `PyBlockContext::sub_` via `std::shared_ptr`, and added `kMaxWalkDepth` guards in `MicrodataStep`.

### Fixed

- **Core, JS, WARC, CLI, and Python Edge Cases**: Propagated `ErrorPolicy` / `error_stream` into `ExecutionContext` and `finalize` steps, forwarded JS limits/shims in `perform_extraction`, guarded QuickJS DOM receivers and `note_dom_mutation`, enforced `BufferedStream` buffer limits/compaction and WARC header validation, fixed Windows stdio binary mode in WARC handling, and tightened CLI/Python argument validation (`os.PathLike` support, GIL releases, and `std::call_once` debug step registration).
- **Build & CI Fixes**: Resolved MinGW-w64 build failures in `absl_time_zone` and `cli`, gated third-party warning suppression behind `XSEL_SUPPRESS_THIRD_PARTY_WARNINGS`, output `xsel2` and `xsel2_wasm` binaries to `CMAKE_BINARY_DIR`, capped parallel CMake CI jobs, and added a manual workflow for building/publishing `xsel2-dbg`.
- **Docs & Examples**: Updated documentation manuals, README, and docs-site styling/content; achieved full Python stub and DSL step coverage across examples and `test_examples.py`.

### DSL Backward Compatibility

Verified against released `v0.5.1`, `v0.6.0`, `v0.7.0`, and `v0.8.0` artifacts across 84 historical `.dsl` fixtures on both `libxml2` and `Lexbor` backends:

- **From `v0.8.0` (39/40 exact match)**: Full syntax and output compatibility; `js_debug` trace output now includes the additive `"needed_mocks"` array.
- **From `v0.7.0` (34/36 exact match)**: Full syntax compatibility; the two `0.8.0` output changes are full-precision float strings in fuzzy similarity scores (`lev_scores_str`) and RFC 3986 query acceptance of bracketed parameters (e.g., `?filter[color]=blue`) in URL filtering steps.
- **From `v0.6.0` (4/4 exact match)**: Full syntax and output compatibility.
- **From `v0.5.1` (2/4 exact match)**: `replace_exact` (unified into `replace` in `0.6.0`) and `jsonpath_replace` (removed in `0.6.0`) are no longer supported.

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
