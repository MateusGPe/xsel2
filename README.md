<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/MateusGPe/xsel2/main/docs/images/xsel2-banner-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/MateusGPe/xsel2/main/docs/images/xsel2-banner-light.svg" />
    <img alt="xsel2 — Extract clean, typed JSON from messy HTML and embedded script JS states at C++20 speed" src="https://raw.githubusercontent.com/MateusGPe/xsel2/main/docs/images/xsel2-banner-light.svg" width="100%" />
  </picture>
</p>

[![CI](https://github.com/MateusGPe/xsel2/actions/workflows/ci.yml/badge.svg)](https://github.com/MateusGPe/xsel2/actions/workflows/ci.yml)
[![Deploy Docs & WASM Playground](https://github.com/MateusGPe/xsel2/actions/workflows/deploy.yml/badge.svg)](https://github.com/MateusGPe/xsel2/actions/workflows/deploy.yml)
[![Pack & Publish scraperpy](https://github.com/MateusGPe/xsel2/actions/workflows/python-package.yml/badge.svg)](https://github.com/MateusGPe/xsel2/actions/workflows/python-package.yml)
[![PyPI Downloads](https://static.pepy.tech/personalized-badge/xsel2?period=total&units=INTERNATIONAL_SYSTEM&left_color=BLACK&right_color=GREEN&left_text=downloads)](https://pepy.tech/projects/xsel2)
[![PyPI](https://img.shields.io/pypi/v/xsel2)](https://pypi.org/project/xsel2/)
[![Python](https://img.shields.io/pypi/pyversions/xsel2)](https://pypi.org/project/xsel2/)
[![License: MIT](https://img.shields.io/github/license/MateusGPe/xsel2)](https://github.com/MateusGPe/xsel2/blob/main/LICENSE)

**Extract clean, typed JSON from messy HTML and embedded `<script>` JS states at C++20 speed—without a headless browser.**

`xsel2` combines `Lexbor` / `libxml2` / Browser DOM selection (CSS & XPath 1.0/3.1), heuristic JavaScript/JSON object digging, optional sandboxed QuickJS execution (with needed-mock detection & shim state recovery), WARC/WACZ archive streaming & packing, and declarative transformation pipelines into Python bindings (`scraperpy`), a multi-threaded CLI (`xsel2` & `xsel2-dbg`), a compiled `.dsl` language, and an MV3 Browser Extension.

[![Live WASM Playground](https://img.shields.io/badge/Try_It_Live-WASM_Playground-blue?style=for-the-badge)](https://mateusgpe.github.io/xsel2/playground/)
[![Full Documentation](https://img.shields.io/badge/Read_the_Docs-xsel2_Manual-green?style=for-the-badge)](https://mateusgpe.github.io/xsel2/)

**[Try the Live WASM Playground](https://mateusgpe.github.io/xsel2/playground/) · [Read the Full Documentation](https://mateusgpe.github.io/xsel2/) · [Eidos Integration](https://github.com/MateusGPe/xsel2/blob/main/docs/eidos.md) · [Browse Examples](https://github.com/MateusGPe/xsel2/tree/main/examples) · [Changelog](https://github.com/MateusGPe/xsel2/blob/main/CHANGELOG.md)**

> [!IMPORTANT]
> **New: Meet [Eidos](https://mateusgpe.github.io/eidos/) — Zero-Selector Structural Extraction in `xsel2`**
> `xsel2` now embeds **[Eidos](https://mateusgpe.github.io/eidos/)** (`XSEL_USE_EIDOS=ON`) for deterministic structural template induction (`eidos_fit`), compiled model replay with Exam Gates (`eidos_extract`, `--strict-eidos`), and compact HTML/JSON distillation (`eidos_distill`)—with zero LLM calls and zero headless browsers. See the [xsel2 + Eidos Guide](https://github.com/MateusGPe/xsel2/blob/main/docs/eidos.md) or visit [mateusgpe.github.io/eidos](https://mateusgpe.github.io/eidos/).

---

## 10-Second Quick Start

### Python (`scraperpy`)

Requires **Python 3.10+**.

```bash
pip install xsel2        # Lexbor HTML5 DOM backend + QuickJS (default)
# Or for libxml2 XML/HTML + XPath 1.0:
pip install xsel2-xml
```

```python
import scraperpy as sp

html = '<html><body><h1>  Mechanical Keyboard  </h1><script>window.__STATE__ = {sku: "MK-75", inStock: true};</script></body></html>'
s = sp.ScraperPy().find("h1").trim().set("title")
s.select("script").text().js_block("window.__STATE__ =").parse_js("state")
print(s.from_string(html))
```

### CLI (`xsel2`)

> **Note:** `pip install xsel2` installs the `scraperpy` Python package. To build the standalone `xsel2` CLI binary, see [Building from Source (C++20)](#building-from-source-c20) below.

```bash
# Pipe HTML from curl and extract with a CSS selector
curl -sL https://example.com | xsel2 -s "h1" -c

# Multi-threaded batch scraping or WARC/WACZ archive streaming to NDJSON (-j 0 auto-detects CPU threads)
xsel2 -d examples/product.dsl -n summary --batch examples/*.html -j 0
xsel2 -d examples/product.dsl -n summary --warc crawl.warc.zst -j 0
```

---

## Why `xsel2`?

| Feature | `xsel2` (`scraperpy`) | `BeautifulSoup4` | `lxml` / `parsel` |
| --- | --- | --- | --- |
| **Core Engine** | **C++20** (`Lexbor`/`libxml2` + `re2` + `jsoncons`) | Python (+ optional C parser) | C (`libxml2`) + Python |
| **CSS & XPath Support** | **CSS + XPath 1.0 & 3.1** | CSS (`soupsieve`), no XPath | CSS + XPath 1.0 |
| **Native JS `window.__STATE__` Parsing** | **Built-in JS/JSON digger** (no JS runtime) | None (manual regex + `json`) | None (manual regex + `json`) |
| **Cleaning & Transform Pipelines** | **Built-in fluent steps & `.dsl`** | Manual Python loops | Limited (`.re()` / chaining) |
| **Multi-threaded CLI Batching** | **Built-in `xsel2 --batch -j 0` (NDJSON)** | None (library only) | None (library only) |

---

## 30-Second Before vs. After

Turn real-world HTML into typed JSON in a 12-line `.dsl` pipeline (no JS runtime required):

- Clean whitespace-padded text, parse formatted prices (`$1,299.50`), and resolve lazy `data-src` / relative URLs.
- Zip `<dt>`/`<dd>` pairs into structured key-value objects.
- Extract embedded `<script>` JS objects with unquoted keys, comments, and trailing commas.

**Before (`card.html`)**

```html
<article class="product-card">
  <h1 class="title">  Mechanical   Keyboard   Pro  </h1>
  <span class="price">$1,299.50</span>
  <img class="hero" src="/img/placeholder.png" data-src="/img/mk-pro.webp" />
  <a class="manual" href="/docs/mk-pro.pdf">User Manual</a>
  <dl class="specs">
    <dt>Switch</dt><dd>Tactile Brown</dd>
    <dt>Layout</dt><dd>75% Compact</dd>
  </dl>
  <script>
    window.__STATE__ = {
      sku: "MK-75", // unquoted keys & comments
      rating: 4.8,
      inStock: true,
    };
  </script>
</article>
```

**After (`product.dsl` — 12 lines)**

```xsel2
let base = "https://shop.example"
product = Scraper()
  .$("article.product-card") {
    find("h1.title") | clean -> "title"
    | find(".price") | to_number(key="price")
    | find("img.hero", Attribute, ["data-src", "src"]) | url_join(base) -> "image"
    | find("a.manual", Attribute, "href") | url_join(base) -> "manual_url"
    | find_all("dl.specs dt") | clean -> "_k"
    | find_all("dl.specs dd") | clean -> "_v"
    | zip_keys("_k", "_v", "specs") | omit_keys(["_k", "_v"])
  }
  .$("script") { text | js_block("window.__STATE__ =") | parse_js("state") }
```

**Output (`xsel2 -d product.dsl -n product --html card.html`)**

```json
{
    "image": "https://shop.example/img/mk-pro.webp",
    "manual_url": "https://shop.example/docs/mk-pro.pdf",
    "price": 1299.5,
    "specs": {
        "Layout": "75% Compact",
        "Switch": "Tactile Brown"
    },
    "state": {
        "inStock": true,
        "rating": 4.8,
        "sku": "MK-75"
    },
    "title": "Mechanical Keyboard Pro"
}
```

See [`xsel2` DSL Mental Model](https://github.com/MateusGPe/xsel2/blob/main/docs/dsl/mental-model.md) and the [Pipeline Steps Reference](https://github.com/MateusGPe/xsel2/blob/main/docs/dsl/steps-reference.md) for the full language and step reference.

---

## Features

- **Fetch-Agnostic & Zero-I/O Architecture**: Designed to drop into existing fetch pipelines (`curl_cffi` with TLS/JA3 impersonation, `httpx`, `curl`, or headless browsers like Playwright) without owning sockets, competing with async event loops, or breaking anti-bot/proxy setups. `xsel2` runs strictly CPU-bound and deterministic on in-memory HTML/XML via `libxml2`, `lexbor`, or the host browser DOM (`XSEL_USE_BROWSER_DOM`), streams local `.warc`/`.warc.gz`/`.warc.zst`/`.wacz` archives (`XSEL_USE_WARC`), extracts `<script>` objects heuristically (`digger`), and optionally runs sandboxed QuickJS (`-DXSEL_USE_QUICKJS=ON`, default) with `fetch` offline-mocked via `js_mock_fetch`.
- **HTML/XML Scraping & `xsel2` DSL**: CSS selectors & XPath 1.0 / 3.1 extraction (`lxml2-query`, `libxml2`, `lexbor`, or Browser DOM via `XSEL_USE_BROWSER_DOM`), single-pass multi-field extraction (`find`, `find_all`, `extract_fields`), HTML tables/dl/forms/links/media, Readability article extraction, and a compiled `.dsl` pipeline language with `let`, `pipe`/`use`, `include`, `tee`, `each`, `when_*`, `skip_if_*`, `abort_if_exists`, `save`/`restore`, and `finalize` (plus Python `with` block contexts).
- **JS/JSON Digger, Hydration & Sandboxed QuickJS**: Heuristically extracts and parses embedded `<script>` JS/JSON objects (`js_block`, `js_blocks`, `parse_js`), comments, string concatenations, and typed scalars without a JS runtime, plus SvelteKit `parse_devalue`, Next.js `parse_rsc`, and HLS `parse_m3u8`. When built with `XSEL_USE_QUICKJS=ON` (default), also supports sandboxed QuickJS DOM-aware execution (`exec_scripts`, `eval_js`), mocking (`js_mock`, `js_mock_fn`, `js_mock_fetch`), spies (`js_spy`), needed-mock auto-detection (`--js-detect-mocks`, `js_needed_mocks()`), shim state recovery (`js_shim_state`, `--js-shim-state`), and trace debugging (`js_debug`).
- **WARC & WACZ Web Archive Streaming & Packing**: Stream `.warc`, multi-member `.warc.gz`, multi-frame `.warc.zst` (including embedded skippable dictionary frames), and `.wacz` bundles (`datapackage.json`) via `--warc` / `scrape_warc()` / `WarcReader`, or pack new archives via `--pack-warc` / `WarcWriter`.
- **Open Metadata Standards**: Extracts and normalizes `extract_meta` (OpenGraph, Twitter Cards, JSON-LD, Dublin Core, Citation, Robots), `microdata`, `rdfa`, `microformats`, `coins`, and `format_metadata` profiles.
- **Zero-Selector Structural Induction ([Eidos](https://mateusgpe.github.io/eidos/))**: Induce reusable extraction models (`eidos_fit`), replay compiled models with Exam Gates (`eidos_extract`, `--strict-eidos`, `--eidos-context`), and distill noisy DOMs into compact HTML/JSON (`eidos_distill`) when built with `XSEL_USE_EIDOS=ON` (default).
- **Multi-Pattern & Fuzzy Algorithms**: Compressed-DFA Aho-Corasick matcher (`AhoCorasick`, `filter`, `replace`, `extract_many`) and UTF-8 Jaro-Winkler / Levenshtein fuzzy matching (`fuzzy_filter`, `similarity`).
- **JSON, CSV & Schema Queries**: JMESPath, JSONPath, JSON Schema validation, and CSV parsing/serialization powered by `jsoncons`.
- **Text, URL, Date, Phone, Crypto & Unicode**: RE2 regex filtering/replacement/extraction, RFC 3986 URL normalization & `parse_srcset`/`css_url`, `absl::Time` date & duration parsing, `format_phone`/`extract_phones` (built-in RE2 or optional `libphonenumber`), `utf8proc` Unicode normalization, `decode_cf_email`/`rot13`/`visible_text`, `FNV-1a 64`/`SHA-256`/Base64, and `decrypt_aes128`.
- **Telemetry, Error Policies & Safety Limits**: `ErrorPolicy` (`LogAndContinue`, `ThrowOnError`, `CollectErrors`), 35-counter `ExtractionMetrics` (`--metrics`, `--metrics-file`), `--strict-js`, `--strict-eidos`, `--max-scan-bytes`, `--max-digger-tokens`, QuickJS sandbox bounds (`--js-timeout-ms`, `--js-memory-mb`, `--js-debug`), and optional `xsel_debug` step-execution tracing (`xsel2-dbg`, `DebugSession`, `-e/--eval`).
- **5 Targets**: Multi-threaded CLI (`xsel2 --batch -j 0`, `xsel2 --warc`, `xsel2 -e '...'`, plus `xsel2-dbg` when built with `XSEL_ENABLE_DEBUG_TRACE=ON`), Python bindings (`scraperpy` with `.pyi` stubs), C++20 static libraries (`xsel_common`, `digger`, `xsel_query`, `scraper`, `warc`), WebAssembly (`xsel2` Playground with Step Trace UI), and an **MV3 Browser Extension** (`packages/browser-extension/` with `xsel2_sdk.js` & CSP-safe `@cb:` callbacks).

See the [Complete Features Catalog](https://github.com/MateusGPe/xsel2/blob/main/docs/features.md) for the full categorized matrix of all 154 steps, 18 aliases, CLI flags, Python symbols, C++ APIs, and CMake options.

---

## Documentation

| Guide | Description |
| --- | --- |
| [Website & Interactive Docs](https://mateusgpe.github.io/xsel2/) | Full documentation site |
| [Live WASM Playground](https://mateusgpe.github.io/xsel2/playground/) | Interactive browser-based `xsel2` DSL & HTML playground |
| [Quickstart](https://github.com/MateusGPe/xsel2/blob/main/docs/quickstart.md) | Prerequisites, CMake presets, helper scripts, building, testing, and 5-minute walkthrough |
| [Eidos Integration](https://github.com/MateusGPe/xsel2/blob/main/docs/eidos.md) | Zero-selector structural induction (`eidos_fit`), compiled extraction (`eidos_extract`), and distillation (`eidos_distill`) |
| [Features Catalog](https://github.com/MateusGPe/xsel2/blob/main/docs/features.md) | Complete categorized inventory of all 154 steps, 18 aliases, CLI flags, Python symbols, C++20 APIs, and CMake options |
| [CLI Reference](https://github.com/MateusGPe/xsel2/blob/main/docs/cli.md) | `xsel2` CLI (single input, `stdin` pipe, and multi-threaded `--batch`) |
| [Python Bindings (`scraperpy`)](https://github.com/MateusGPe/xsel2/blob/main/docs/python.md) | `ScraperPy`, `Document`, `scrape_many`, `InsertMode`, `AhoCorasick`, `.dsl` loading, JSON queries, and `pip`/`uv` packaging |
| [`xsel2` DSL Manual](https://github.com/MateusGPe/xsel2/blob/main/docs/dsl/mental-model.md) | [Mental Model](https://github.com/MateusGPe/xsel2/blob/main/docs/dsl/mental-model.md), [Grammar & Control Flow](https://github.com/MateusGPe/xsel2/blob/main/docs/dsl/grammar-and-control-flow.md), and [Pipeline Steps Reference](https://github.com/MateusGPe/xsel2/blob/main/docs/dsl/steps-reference.md) |
| [Cookbook & Recipes](https://github.com/MateusGPe/xsel2/blob/main/docs/recipes/ecommerce-scraping.md) | End-to-end guides: [E-Commerce](https://github.com/MateusGPe/xsel2/blob/main/docs/recipes/ecommerce-scraping.md), [JS Hydration](https://github.com/MateusGPe/xsel2/blob/main/docs/recipes/js-state-and-hydration.md), and [Tables, Metadata & Batching](https://github.com/MateusGPe/xsel2/blob/main/docs/recipes/tables-metadata-and-batching.md) |
| [C++20 API Guide](https://github.com/MateusGPe/xsel2/blob/main/docs/cpp-api.md) | Embedding `scraper`, `digger`, `xsel_query`, and `xsel_common` |
| [Exhaustive Examples Index](https://github.com/MateusGPe/xsel2/blob/main/examples/EXAMPLES_INDEX.md) | Complete coverage matrix of all DSL steps, `scraperpy` methods, and `xsel2` CLI flags |
| [Examples](https://github.com/MateusGPe/xsel2/tree/main/examples) | Runnable [`sample.html`](https://github.com/MateusGPe/xsel2/blob/main/examples/sample.html), [`product.dsl`](https://github.com/MateusGPe/xsel2/blob/main/examples/product.dsl), [`scrape_example.py`](https://github.com/MateusGPe/xsel2/blob/main/examples/scrape_example.py), [`metadata.dsl`](https://github.com/MateusGPe/xsel2/blob/main/examples/metadata.dsl) / [`metadata_sample.html`](https://github.com/MateusGPe/xsel2/blob/main/examples/metadata_sample.html), [`marketplace.dsl`](https://github.com/MateusGPe/xsel2/blob/main/examples/marketplace.dsl) / [`marketplace_example.py`](https://github.com/MateusGPe/xsel2/blob/main/examples/marketplace_example.py), and complete all-steps showcase [`all_steps_showcase.dsl`](https://github.com/MateusGPe/xsel2/blob/main/examples/all_steps_showcase.dsl) / [`all_steps_showcase.py`](https://github.com/MateusGPe/xsel2/blob/main/examples/all_steps_showcase.py) |

Type stubs for `scraperpy` are provided in [`scraperpy-stubs/_scraperpy.pyi`](https://github.com/MateusGPe/xsel2/blob/main/scraperpy-stubs/_scraperpy.pyi).

---

## Limitations

- **Parser & regex bounds**: `digger` and `jsoncons` enforce `MAX_PARSE_DEPTH = 512` / `MAX_JSON_DEPTH = 512` (configurable `json_parse` `max_nesting_depth = 1024`). Regex steps use `re2` (linear-time, no lookahead/lookbehind/backreferences), and fuzzy matching case-insensitivity performs full Unicode case folding with NFC composition via `utf8proc`.
- **Build & backend options**: DOM backend (`LXML2_QUERY_BACKEND=LIBXML2|LEXBOR`), QuickJS (`XSEL_USE_QUICKJS`), XPath 3.1 (`XSEL_USE_XPATH3`), AES-128-CBC (`XSEL_USE_AES`), and phone extraction (`XSEL_USE_PHONE`) are compile-time options (all enabled by default with `LIBXML2`), with Google `libphonenumber` optional (`XSEL_USE_LIBPHONENUMBER`).

See the [Features Catalog](https://github.com/MateusGPe/xsel2/blob/main/docs/features.md#limitations) and [Pipeline Steps Reference](https://github.com/MateusGPe/xsel2/blob/main/docs/dsl/steps-reference.md#limitations) for the full engine-by-engine breakdown.

---

## Degradation Detection

`xsel2` provides built-in telemetry and strictness controls to catch silent extraction drift (such as upstream HTML layout changes or truncated `<script>` payloads) in CI and production:

- **25-counter `ExtractionMetrics`**: Tracks `bytes_scanned`, `js_block_*`, `parse_js_*`, `selector_attempts`/`selector_misses`, `xpath_attempts`/`xpath_misses`/`xpath_errors`, `json_parse_failures`, `csv_parse_failures`, `structured_parse_failures`, `dict_key_misses`, `step_errors`, and QuickJS counters (`js_eval_attempts`, `js_eval_errors`, `js_scripts_executed`, `js_dom_mutations`) — exposed via `--metrics`/`--metrics-file` in CLI, `s.metrics()` in Python, and `metrics()` in C++.
- **Strict JS & safety caps**: Enable `--strict-js` / `set_strict_js(true)` to fail visibly on `js_block` or `parse_js` degradation, and bound work with `--max-scan-bytes` / `--max-digger-tokens`.
- **Error policies & DSL guards**: Switch from `ErrorPolicy::LogAndContinue` to `ThrowOnError` or `CollectErrors`, and use `abort_if_exists`, `skip_if_exists`, and `skip_if_empty` to gate broken pages.

---

## Building from Source (C++20)

Requires a C++20 compiler (GCC, Clang, or MSVC), CMake >= 3.24, and Python 3 dev headers. Dependencies (`jsoncons`, `pybind11`, `lxml2-query`, `abseil-cpp`, `re2`, `utf8proc`, `quickjs` when `XSEL_USE_QUICKJS=ON`, and `Catch2` when `BUILD_TESTING=ON`) are fetched automatically via [CPM.cmake](https://github.com/MateusGPe/xsel2/blob/main/cmake/CPM.cmake). `libxml2` uses the system package if found, and falls back to fetching `GNOME/libxml2` via CPM otherwise (controlled by `-DXSEL_FETCH_LIBXML2=AUTO|ON|OFF`). DOM backend selection (`-DLXML2_QUERY_BACKEND=LIBXML2|LEXBOR`), QuickJS (`-DXSEL_USE_QUICKJS=ON|OFF`), XPath 3.1 (`-DXSEL_USE_XPATH3=ON|OFF`), AES-128-CBC (`-DXSEL_USE_AES=ON|OFF`), and phone extraction (`-DXSEL_USE_PHONE=ON|OFF`) are enabled by default (with `LIBXML2`), with optional `-DXSEL_USE_LIBPHONENUMBER=ON|OFF` to use Google `libphonenumber`.

```bash
cmake --preset debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Or run `./scripts/build_and_test.sh`. `CMakePresets.json` also provides `release`, `asan-ubsan`, `lexbor`, `lexbor-release`, `lite`, `lite-release`, `full`, `debug-trace`, and `wasm-browser-dom` presets. For multi-mode sanitizers (`asan`, `ubsan`, `ubsan-strict`, `tsan`, `msan`), libFuzzer targets, and code coverage, use `./scripts/run_sanitizers_and_fuzz.sh --profile quick|ci|fuzz-smoke|fuzz-extreme|fuzz-deep|full` or `python3 scripts/coverage_report.py --build-dir build-cov` (see [Sanitizers, Fuzzing & Coverage](https://github.com/MateusGPe/xsel2/blob/main/docs/quickstart.md#sanitizers-fuzzing--coverage)). To build/install the `scraperpy` Python package via `scikit-build-core`, run `uv pip install .` (or `./scripts/pack_python.sh --clean --test`). See [Quickstart](https://github.com/MateusGPe/xsel2/blob/main/docs/quickstart.md) for install, helper scripts, and preset details.

To run the repository Python examples against a local CMake build:

```bash
PYTHONPATH=build:. python3 examples/scrape_example.py
PYTHONPATH=build:. python3 examples/marketplace_example.py
PYTHONPATH=build:. python3 examples/all_steps_showcase.py
```

---

## Project Structure

- `src/common/` — Aho-Corasick, UTF-8 utilities, JSON helpers
- `src/digger/` — Tokenizer, scalar parser, and JS/JSON object digger
- `src/query/` — JMESPath and JSONPath query engine
- `src/scraper/` — Extraction pipeline, merge logic, DSL parser, and pipeline steps
- `src/warc/` — WARC/WACZ archive reader, writer, and stream codecs
- `src/wasm/` — WebAssembly bindings for the Playground and Browser DOM extension
- `src/cli/` — `xsel2` executable
- `src/python/` — `pybind11` bindings (`_scraperpy`)
- `packages/` — `xsel_debug` (`xsel2-dbg`, `_scraperpy_debug`) and MV3 browser extension (`browser-extension/`)
- `scraperpy/` & `scraperpy-stubs/` — Python wrapper, `py.typed`, and `.pyi` type stubs
- `scripts/` — Build, test, sanitizer/fuzzing, coverage, and Python wheel packaging helper scripts (`build.sh`, `test.sh`, `build_and_test.sh`, `run_sanitizers_and_fuzz.sh`/`.py`, `coverage_report.py`, `pack_python.sh`)
- `docs/` & `examples/` — User guides, API references, and runnable examples
- `tests/` — Catch2 C++ unit test suite (including `test_adversarial.cpp` and `test_raii_multithread.cpp`), `tests/fuzz/` (7 dual-mode libFuzzer/replay targets, dicts, and seed corpora), CMake CLI tests, and `pytest` suites (`test_python.py`, `test_cli.py`)
