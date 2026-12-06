<p>
  <a href="../README.md">
    <img src="./images/xsel2-logo.svg" alt="xsel2" width="40" align="left" />
  </a>
</p>

# Complete Features Catalog

<br clear="left" />

`xsel2` is a C++20 HTML/XML, JavaScript-state, and JSON/CSV extraction engine with a compiled `.dsl` pipeline language, Python bindings (`scraperpy`), a multi-threaded CLI (`xsel2`), and a WebAssembly browser target.

---

## 1. Core Engines & Libraries

| Component | Backing Technology | Capabilities |
| --- | --- | --- |
| **DOM & XPath Engine** | `libxml2` or `lexbor` + `lxml2-query` | CSS selectors, XPath 1.0 (`xpath`), XPath 3.1 (`xpath3`), single-pass multi-field extraction (`find`, `find_all`, `extract_fields`), HTML/outerHTML/tag/class/attribute inspection |
| **Embedded QuickJS Runtime** | `quickjs-ng` (`XSEL_USE_QUICKJS=ON`) | Sandboxed DOM-aware JS execution (`exec_scripts`, `eval_js`) with browser shims, value/function/`fetch` mocks (`js_mock*`), call spies (`js_spy`), and trace debugging (`js_debug`) |
| **JS / JSON Digger** | Custom heuristic tokenizer & scalar parser (`digger`) | Extracts `<script>` assignment/object blocks (`js_block`, `js_blocks`) and parses JS object literals (unquoted keys, comments, single quotes, trailing commas, `undefined`, `+` string concatenation) without a JS runtime |
| **Hydration & Playlist Parsers** | Built-in `scraper` parsers | SvelteKit `devalue` (`parse_devalue`), Next.js App Router RSC payloads (`parse_rsc`), and HLS `.m3u8` playlists (`parse_m3u8`) |
| **JSON, CSV & Query Engine** | `jsoncons` (`xsel_query`) | Strict & relaxed JSON parsing/serialization (`json_parse`, `json_dump`), JMESPath (`jmespath`), JSONPath (`jsonpath`), JSON Schema validation (`json_schema`), CSV parsing/serialization (`csv_parse`, `csv_dump`) |
| **Regex & Multi-Pattern Search** | `re2` + compressed-DFA `AhoCorasick` | Linear-time regex replace/filter/extract/find-all/named-groups; multi-pattern literal matching (`filter`, `extract_many`, `replace` mapping, standalone `AhoCorasick`) |
| **Fuzzy Matching & Unicode** | `utf8proc` + custom UTF-8 similarity | Unicode normalization (`NFC`, `NFD`, `NFKC`, `NFKD`), accent stripping, UTF-8 Jaro-Winkler & Levenshtein similarity (`fuzzy_filter`, `similarity`) |
| **Dates, Durations & Numbers** | `abseil-cpp` (`absl::Time`) + locale-independent parser | Human/ISO/custom date parsing & formatting (`parse_date`), ISO-8601/human duration parsing (`parse_duration`), localized & compact-suffix (`1.2K`, `3.5M`) number parsing (`parse_number`, `to_int`, `to_float`, `to_bool`) |
| **Phone Extraction & Formatting** | Built-in RE2 engine or optional Google `libphonenumber` | Region-aware phone formatting (`format_phone`: `e164`, `international`, `national`, `digits`) and multi-number extraction (`extract_phones`) |
| **Crypto, Encoding & Deobfuscation** | Header-only AES-128-CBC + SHA-256/FNV-1a/Base64 | `decrypt_aes128`, `hash` (`fnv1a64`, `sha256`), `base64_encode`/`base64_decode`, `decode_cf_email`, `rot13`, `reverse_text`, `visible_text`, `unescape`, `unescape_html` |

---

## 2. Distribution Targets & Interfaces

| Interface | Entry Point | Highlights |
| --- | --- | --- |
| **CLI (`xsel2`)** | `src/cli/main.cpp` | Quick CSS mode (`-s`), `.dsl` file mode (`-d`, optional `-n`), `stdin` piping, multi-threaded `--batch` (`-j 0` auto-threads) with `--ndjson`, `--json-array`, `--json-object`, `--out-dir`, `--metrics`, `--metrics-file`, `--strict-js`, `--max-scan-bytes`, `--max-digger-tokens`, and QuickJS controls (`--js-timeout-ms`, `--js-memory-mb`, `--js-url`, `--js-debug`, `--js-trace-file`, `--js-strict-missing`, `--js-auto-stub-missing`, `--js-mock`) |
| **Python (`scraperpy`)** | `pip install xsel2` / `scraperpy/__init__.py` | `ScraperPy` fluent API, `Document` single-parse reuse, `scrape_many`, `Value`, `InsertMode`, `InsertOptions`, `ErrorPolicy`, `AhoCorasick`, `parse_dsl_string`, `load_scrapers`, `parse_js`, `json_parse`, `jmespath_eval`, `jsonpath_query`, `json_schema_validate`, plus `.pyi` type stubs & `py.typed` |
| **C++20 Libraries** | `xsel_common`, `digger`, `xsel_query`, `scraper` | Zero-overhead embedding via CMake, `ScraperBuilder` fluent API, `DslParser`, `ExtractionMetrics`, `ErrorPolicy` |
| **WebAssembly** | `src/wasm/wasm_entry.cpp` | Powers the browser-based [WASM Playground](https://mateusgpe.github.io/xsel2/playground/) running the real C++20 engine client-side |

---

## 3. `xsel2` DSL Language & Control Flow

- **Variables & Interpolation**: Top-level `let name = value` declarations and `${var}` string interpolation (escape with `\${var}`).
- **Reusable Pipe Chains**: `pipe name { ... }` definitions invoked via `use(name)`.
- **Composition & Inheritance**: `include(other_scraper)` to inherit extractors and `finalize` steps; `finalize { ... }` for post-processing steps.
- **Branching & Iteration**: `tee { ... }` / `branch { ... }` (isolated value stack), `each(selector) { ... }` (per-element sub-pipeline), `save(name)` / `restore(name)` (named stack checkpoints).
- **Conditionals & Guards**: `when_exists(selector) { ... }`, `unless_exists(selector) { ... }`, `when_match(pattern, flags="") { ... }`, `skip_if_exists(selector)`, `skip_if_empty()`, `abort_if_exists(selector, key="", reason="")`.
- **Shorthand Operators**:
  - `$("css")` / `.select("css")` block syntax and implicit root `.select(...)`
  - `@attr` for `attr("attr")`, `?? "fallback"` for `default("fallback")`, `[0]` / `[-1]` / `[start:end]` for `first` / `last` / `slice`
  - `-> "key"` (`set`), `>> "key"` (`append_to`), `as "key"` (`set` alias)
  - Comments (`#`, `//`, `/* ... */`), single/double/multiline strings, `=`, `:`, `:=` scraper declarations, and `.` / `|` / `|>` step separators.

---

## 4. Complete Pipeline Steps Inventory (124 Steps + 18 Aliases)

See [DSL & Pipeline Steps Reference](dsl-and-steps.md) for full parameter signatures and defaults.

| Category | Canonical Steps |
| --- | --- |
| **DOM, Selection & XPath (13)** | `select`, `text`, `attr`, `find`, `find_all`, `extract_fields`, `html`, `outer_html`, `tag_name`, `classes`, `attrs`, `xpath`, `xpath3` |
| **Text Cleaning & Manipulation (16)** | `trim`, `squish`, `lower`, `upper`, `unescape`, `unescape_html`, `replace`, `split`, `join`, `prepend`, `append`, `drop_empty`, `substring`, `strip_comments`, `strip_tags`, `slugify` |
| **Unicode & Encoding (5)** | `unicode_normalize`, `strip_accents`, `base64_encode`, `base64_decode`, `hash` |
| **URLs, Srcset & CSS URL (8)** | `resolve_url`, `url_part`, `query_param`, `query_params`, `strip_query`, `filter_urls`, `parse_srcset`, `css_url` |
| **Regex, Aho-Corasick & Fuzzy (9)** | `regex_replace`, `regex_filter`, `regex_extract`, `regex_find_all`, `regex_groups`, `filter`, `extract_many`, `fuzzy_filter`, `similarity` |
| **Slicing, Ordering & Defaults (9)** | `first`, `last`, `nth`, `slice`, `unique`, `sort`, `reverse`, `default`, `map_values` |
| **Types, Numbers, Dates & Phone (8)** | `parse_number`, `parse_duration`, `parse_date`, `to_int`, `to_float`, `to_bool`, `format_phone`, `extract_phones` |
| **JS Digger, JSON, CSV & Queries (10)** | `js_block`, `js_blocks`, `parse_js`, `json_parse`, `json_dump`, `csv_parse`, `csv_dump`, `jmespath`, `jsonpath`, `json_schema` |
| **Dictionary & Array Transforms (13)** | `set`, `append_to`, `count`, `flatten`, `pick_keys`, `omit_keys`, `rename_keys`, `merge_keys`, `zip_keys`, `coalesce_keys`, `cast_keys`, `sort_array`, `deduplicate` |
| **Structured Extraction & Readability (7)** | `table`, `dl`, `forms`, `microdata`, `extract_links`, `extract_media`, `readability` |
| **Open Metadata Standards (5)** | `extract_meta`, `rdfa`, `microformats`, `coins`, `format_metadata` |
| **Deobfuscation & Hydration (8)** | `decode_cf_email`, `rot13`, `reverse_text`, `visible_text`, `decrypt_aes128`, `parse_devalue`, `parse_rsc`, `parse_m3u8` |
| **Embedded QuickJS, Mocking & Debugging (7)** | `exec_scripts`, `eval_js`, `js_mock`, `js_mock_fn`, `js_mock_fetch`, `js_spy`, `js_debug` |
| **State, Guards & Diagnostics (6)** | `save`, `restore`, `skip_if_exists`, `skip_if_empty`, `abort_if_exists`, `debug` |

**18 DSL Step Aliases**:
`strip` → `trim`, `clean` / `normalize_whitespace` → `squish`, `sub` → `regex_replace`, `grep` → `regex_filter`, `extract` → `regex_extract`, `as` → `set`, `limit` → `first`, `dedup` → `unique`, `extract_js_block` → `js_block`, `extract_js_blocks` → `js_blocks`, `json` → `json_parse`, `to_number` → `parse_number`, `url_join` → `resolve_url`, `inner_html` → `html`, `fields` → `extract_fields`, `cf_decode_email` → `decode_cf_email`, `str_reverse` → `reverse_text`.

**6 `Value` Modes (`find` / `find_all` / `extract_fields`)**:
`Text` (`text`), `OwnText` (`own_text`), `Attribute` (`attr`), `ElementExists` (`exists`), `AttributeExists` (`attr_exists`), `Adjacent` (`adjacent`).

**5 `InsertMode` Collision Policies (`set` / `InsertOptions`)**:
`Default`, `Overwrite`, `AppendToList`, `UniqueSuffix`, `Merge` (plus `allow_empty` and `nested_path` dot-notation).

---

## 5. Error Policies, Limits & Telemetry

- **`ErrorPolicy`** (C++ & Python):
  - `LogAndContinue` (default): logs step errors and continues extraction.
  - `ThrowOnError`: throws immediately on the first step error.
  - `CollectErrors`: records formatted errors in `errors()` without printing (`clear_errors()` resets).
- **Safety Limits & Strict Mode** (C++, Python, CLI):
  - `set_strict_js(bool)` / `--strict-js`: fail visibly when `js_block` or `parse_js` degrades (prefix miss, unbalanced braces, depth overflow, or scan/token cap hit).
  - `set_max_scan_bytes(N)` / `--max-scan-bytes <N>`: cap bytes scanned by `js_block` (`0` = unlimited).
  - `set_max_digger_tokens(N)` / `--max-digger-tokens <N>`: cap tokens parsed by `parse_js` (`0` = unlimited).
- **`ExtractionMetrics`** (25 counters exposed via `metrics()` / `--metrics` / `--metrics-file`):
  `bytes_scanned`, `js_block_attempts`, `js_block_hits`, `js_block_prefix_misses`, `js_block_unbalanced`, `js_block_limit_exceeded`, `parse_js_attempts`, `parse_js_empty`, `parse_js_partial`, `parse_js_depth_overflows`, `parse_js_limit_exceeded`, `json_parse_failures`, `csv_parse_failures`, `structured_parse_failures`, `selector_attempts`, `selector_misses`, `xpath_attempts`, `xpath_misses`, `xpath_errors`, `dict_key_misses`, `step_errors`, `js_eval_attempts`, `js_eval_errors`, `js_scripts_executed`, `js_dom_mutations`.

---

## 6. CMake Build Options

| Option | Default | Effect |
| --- | --- | --- |
| `LXML2_QUERY_BACKEND` | `LIBXML2` | DOM parser backend for `lxml2-query`: `LIBXML2` or `LEXBOR` |
| `XSEL_FETCH_LIBXML2` | `AUTO` | `AUTO` (use system `libxml2` or fetch via CPM), `ON` (always fetch), `OFF` (require system) |
| `XSEL_USE_QUICKJS` | `ON` | Enable embedded QuickJS runtime (`exec_scripts`, `eval_js`, `js_mock*`, `js_spy`, `js_debug`) |
| `XSEL_USE_XPATH3` | `ON` | Enable `xpath3` / `XPath3` via `lxml2-query` XPath 3.1 engine |
| `XSEL_USE_AES` | `ON` | Enable `decrypt_aes128` / `DecryptAes128` (header-only AES-128-CBC) |
| `XSEL_USE_PHONE` | `ON` | Enable `format_phone` and `extract_phones` |
| `XSEL_USE_LIBPHONENUMBER` | `OFF` | Use Google `libphonenumber` instead of the built-in light RE2 phone engine |
| `XSEL_FETCH_LIBPHONENUMBER` | `AUTO` | Fetch `libphonenumber` from source: `AUTO`, `ON`, or `OFF` |
| `XSEL_BUILD_WASM` | `OFF` | Build the `xsel2` WebAssembly module |

---

## Limitations

| Area | Constraint / Behavior |
| --- | --- |
| **Network & JS Execution** | `xsel2` is an offline extraction engine (no live HTTP requests). When built with `-DXSEL_USE_QUICKJS=ON` (default), `exec_scripts` and `eval_js` run inside a sandboxed QuickJS session with DOM shims and offline `fetch` mocks (`js_mock_fetch`). |
| **DOM & XPath** | Choose between `libxml2` and `lexbor` via `-DLXML2_QUERY_BACKEND=LIBXML2\|LEXBOR` (or `-DLXML2_QUERY_HTML5=ON` for `lexbor` HTML5 parsing into a `libxml2` tree). `xpath3` requires `-DXSEL_USE_XPATH3=ON` (default). |
| **JS / JSON Digger** | `js_block` / `parse_js` heuristically tokenize object/array literals (`MAX_PARSE_DEPTH = 512`). Arbitrary JS control flow, function calls, and dynamic expressions are not evaluated. |
| **JSON & CSV** | `MAX_JSON_DEPTH = 512` in `xsel::common`; `json_parse` defaults to `max_nesting_depth = 1024`. |
| **Regex (`re2`)** | Linear-time matching with no lookahead, lookbehind, or backreferences. Default is case-sensitive (`flags=""`). |
| **Fuzzy Matching** | `fuzzy_filter` and `similarity` with `case_sensitive=false` fold ASCII `A-Z` to `a-z` only (not full Unicode case folding). |
| **Phone Engine** | Built-in RE2 backend handles common formats; full carrier/metadata validation requires `-DXSEL_USE_LIBPHONENUMBER=ON`. |
| **WebAssembly** | Single-threaded, in-memory execution only (no local filesystem access or multi-threaded `--batch`). |

---

## Degradation Detection

`xsel2` surfaces silent extraction drift (site redesigns, truncated `<script>` blocks, or malformed payloads) through three complementary layers:

1. **Telemetry (`ExtractionMetrics`)**: Compare attempt vs. failure counters across runs via `s.metrics()` (Python), `last_metrics()` (C++), or `--metrics` / `--metrics-file` (CLI):
   - **DOM/XPath drift**: `selector_misses` vs. `selector_attempts`, `xpath_misses` vs. `xpath_attempts`, `xpath_errors`.
   - **JS digger degradation**: `js_block_prefix_misses`, `js_block_unbalanced`, `js_block_limit_exceeded`, `parse_js_empty`, `parse_js_partial`, `parse_js_depth_overflows`, `parse_js_limit_exceeded`.
   - **Structured/step failures**: `json_parse_failures`, `csv_parse_failures`, `structured_parse_failures`, `dict_key_misses`, `step_errors`.
2. **Strict Mode & Safety Caps**: Use `--strict-js` / `set_strict_js(true)` to fail visibly on any `js_block` or `parse_js` degradation, and bound work with `--max-scan-bytes` / `set_max_scan_bytes` and `--max-digger-tokens` / `set_max_digger_tokens`.
3. **Error Policies & DSL Guards**: Switch `ErrorPolicy` from `LogAndContinue` to `ThrowOnError` or `CollectErrors`, and add `abort_if_exists`, `skip_if_exists`, and `skip_if_empty` guards in `.dsl` pipelines.
