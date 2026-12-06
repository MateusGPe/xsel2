<p>
  <a href="../README.md">
    <img src="./images/xsel2-logo.svg" alt="xsel2" width="40" align="left" />
  </a>
</p>

# Quickstart

<br clear="left" />

Get `xsel2` built, tested, and running in a few minutes.

## Prerequisites

- **C++20 compiler**: GCC 11+, Clang 14+, or MSVC
- **CMake**: 3.24 or newer
- **libxml2 development headers (optional)**: e.g. `libxml2-dev` (Debian/Ubuntu) or `libxml2-devel` (Fedora/RHEL). If not installed on the system, CMake automatically falls back to fetching and building `GNOME/libxml2` via CPM (controlled by `-DXSEL_FETCH_LIBXML2=AUTO|ON|OFF`, default `AUTO`).
- **DOM backend (optional)**: `-DLXML2_QUERY_BACKEND=LIBXML2|LEXBOR` (default `LIBXML2`). `LEXBOR` builds against the Lexbor DOM backend directly.
- **Embedded QuickJS runtime (optional)**: Enabled by default (`-DXSEL_USE_QUICKJS=ON|OFF`, default `ON`) for `exec_scripts`, `eval_js`, `js_mock*`, `js_spy`, and `js_debug`.
- **XPath 3.1 support (optional)**: Enabled by default (`-DXSEL_USE_XPATH3=ON|OFF`, default `ON`) for `xpath3` / `XPath3` via `lxml2-query`.
- **AES-128-CBC decryption (optional)**: Enabled by default (`-DXSEL_USE_AES=ON|OFF`, default `ON`) for `decrypt_aes128` / `DecryptAes128`.
- **Phone extraction & formatting (optional)**: Enabled by default (`-DXSEL_USE_PHONE=ON|OFF`, default `ON`) for `format_phone` and `extract_phones` using the built-in RE2 engine, or Google `libphonenumber` when `-DXSEL_USE_LIBPHONENUMBER=ON` (default `OFF`, fetch controlled by `-DXSEL_FETCH_LIBPHONENUMBER=AUTO|ON|OFF`).
- **Python 3 development headers**: e.g. `python3-dev` (Debian/Ubuntu) or `python3-devel` (Fedora/RHEL), for `_scraperpy` / `scraperpy`
- **Internet access on first configure**: `cmake/CPM.cmake` automatically fetches `jsoncons`, `pybind11`, `lxml2-query`, `abseil-cpp`, `re2`, `utf8proc`, `quickjs` (when `XSEL_USE_QUICKJS=ON`), `Catch2` (when `BUILD_TESTING=ON`), and `libxml2` (when not found on the system).

## Build & Test

`CMakePresets.json` provides eight ready-to-use configure presets:

| Preset | Compiler | Build Directory | Purpose |
| --- | --- | --- | --- |
| `debug` | System default | `build/` | Development & unit tests |
| `release` | System default | `build-release/` | Optimized (`-O3`) binaries & bindings |
| `asan-ubsan` | Clang (`clang` / `clang++`) | `build-asan/` | AddressSanitizer + UndefinedBehaviorSanitizer |
| `lexbor` | System default | `build-lexbor/` | Debug build with Lexbor DOM backend + QuickJS |
| `lexbor-release` | System default | `build-lexbor-release/` | Release build with Lexbor DOM backend + XPath 3.1 + QuickJS + RE2 CSS |
| `lite` | System default | `build-lite/` | Debug build with `libxml2` backend and QuickJS/HTML5/RE2 CSS disabled |
| `lite-release` | System default | `build-lite-release/` | Release build with `libxml2` backend and QuickJS/HTML5/RE2 CSS disabled |
| `full` | System default | `build-full/` | Release build with all optional features enabled (`libxml2`, HTML5, RE2 CSS, XPath 3.1, QuickJS, AES, `libphonenumber`) |

Build and run the Catch2 test suite with the `debug` preset:

```bash
cmake --preset debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

For an optimized release build:

```bash
cmake --preset release
cmake --build build-release -j
ctest --test-dir build-release --output-on-failure
```

### Installing Binaries (Optional)

Each preset sets `CMAKE_INSTALL_PREFIX` to `install/` in the repository root. To install `xsel2` and `_scraperpy`:

```bash
cmake --install build-release
```

### Helper Scripts (`scripts/`)

Convenience scripts wrap CMake presets, CTest filtering, and Python wheel packaging:

```bash
# Configure and build (presets: debug [default], release, asan-ubsan)
./scripts/build.sh -p debug -j 8 [-c|--clean]

# Run tests (optionally build first and/or filter CTest regex)
./scripts/test.sh -p debug [-b|--build] [-R <regex>] [-j 8]

# Build and test in one command
./scripts/build_and_test.sh [-p debug|release|asan-ubsan] [-c|--clean] [-R <regex>] [-j 8]

# Build and verify Python sdist/wheels in dist/
./scripts/pack_python.sh [--wheel-only|--sdist-only] [-p "3.13 3.14"] [-t|--test] [-c|--clean]
```

> **Note:** The `scripts/build.sh`, `scripts/test.sh`, and `scripts/build_and_test.sh` wrappers accept `debug`, `release`, and `asan-ubsan`; invoke `cmake --preset <name>` directly for `lexbor`, `lexbor-release`, `lite`, `lite-release`, and `full`. When `uv` is found during CMake configuration, `ctest` also registers and runs `python_pytest` (`tests/test_python.py`) and `cli_pytest` (`tests/test_cli.py`) alongside the Catch2 C++ tests and `cli_integration_tests`.

## 5-Minute Walkthrough

The `examples/` directory includes a sample HTML page ([`examples/sample.html`](../examples/sample.html)), an `xsel2` DSL scraper file ([`examples/product.dsl`](../examples/product.dsl)), and a Python script ([`examples/scrape_example.py`](../examples/scrape_example.py)).

### 1. Run a quick CSS selector from the CLI

```bash
./build/xsel2 -s "h1.product-title" --html examples/sample.html
```

### 2. Run an `xsel2` (`.dsl`) scraper

```bash
# Run the "summary" scraper from examples/product.dsl
./build/xsel2 -d examples/product.dsl -n summary --html examples/sample.html

# Or stream HTML through stdin (pipe mode)
cat examples/sample.html | ./build/xsel2 -d examples/product.dsl -n summary -c
```

### 3. Run the Python example (`scraperpy`)

Add both the build directory (which contains `_scraperpy*.so`) and the repository root (which contains `scraperpy/`) to `PYTHONPATH`:

```bash
PYTHONPATH=build:. python3 examples/scrape_example.py
PYTHONPATH=build:. python3 examples/table_financial.py
PYTHONPATH=build:. python3 examples/article_news.py
PYTHONPATH=build:. python3 examples/ecommerce_catalog.py
PYTHONPATH=build:. python3 examples/social_hydration.py
PYTHONPATH=build:. python3 examples/structured_extraction.py
PYTHONPATH=build:. python3 examples/deobfuscation_and_hydration.py
PYTHONPATH=build:. python3 examples/open_metadata_standards.py
PYTHONPATH=build:. python3 examples/all_steps_showcase.py
```

## Limitations

- **Offline input (no network I/O)**: `xsel2` does not perform HTTP requests. For pages requiring network fetching or full browser rendering, fetch/render the HTML first (e.g., via `curl`, `httpx`, or Playwright) and pass the HTML to `xsel2`.
- **Heuristic digger vs. QuickJS**: `js_block` and `parse_js` extract JS/JSON-like literals without a JS runtime (`MAX_PARSE_DEPTH = 512`). When built with `-DXSEL_USE_QUICKJS=ON` (default), `exec_scripts` and `eval_js` execute DOM-aware JavaScript inside a sandboxed QuickJS session (with offline `fetch` mocks via `js_mock_fetch`).
- **Lenient defaults**: By default, `ErrorPolicy::LogAndContinue` logs step errors and continues, and missing CSS/XPath selectors produce empty values rather than aborting.

See [Features Catalog](features.md#limitations) for the full engine-by-engine matrix.

## Degradation Detection

Catch upstream HTML/JS layout changes early during your first runs:

- **CLI**: Add `--strict-js` to fail on `js_block`/`parse_js` degradation and `--metrics` (or `--metrics-file metrics.json`) to inspect `selector_misses`, `js_block_prefix_misses`, `parse_js_partial`, and `step_errors`.
- **Python**: Enable `s.set_strict_js(True)` and `s.set_error_policy(scraperpy.ErrorPolicy.CollectErrors)` (or `ThrowOnError`), then inspect `s.errors()` and `s.metrics()`.
- **DSL guards**: Use `abort_if_exists(".captcha")`, `skip_if_exists(".deleted")`, and `skip_if_empty()` to reject broken or placeholder pages.

## Next Steps

- [CLI Reference](cli.md) — `xsel2` options, pipe mode, and multi-threaded batch processing
- [Python Bindings (`scraperpy`)](python.md) — Fluent pipelines, `InsertMode`, `AhoCorasick`, and JSON queries
- [`xsel2` DSL & Pipeline Steps Reference](dsl-and-steps.md) — Complete `xsel2` DSL (`.dsl`) syntax and step-by-step reference
- [C++ API Guide](cpp-api.md) — Linking `scraper`, `digger`, `xsel_query`, and `xsel_common`
