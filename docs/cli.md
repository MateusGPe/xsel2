<p>
  <a href="../README.md">
    <img src="./images/xsel2-logo.svg" alt="xsel2" width="40" align="left" />
  </a>
</p>

# CLI Reference

<br clear="left" />

`xsel2` is a unified command-line HTML/XML scraping tool that supports single inputs, Unix `stdin` pipelines, and multi-threaded batch processing.

## Input Resolution

Arguments marked `<file|str|->` are resolved automatically:
- `-` reads from `stdin`.
- If the value is a readable file path on disk, its contents are read.
- Otherwise, the argument is treated as a literal inline string.

When `--html` is omitted (and `--batch` is not used), `xsel2` reads HTML from `stdin` automatically.

---

## Usage

```text
xsel2 (-d <file> [-n <scraper>] | -s <css>) [--html <file|str|->] [-c]
xsel2 (-d <file> [-n <scraper>] | -s <css>) --batch <file1> [<file2> ...] [--ndjson | --json-array | --json-object | --out-dir <dir>] [-j <N>] [-c]
```

Run `xsel2 --help` (or `-h`) to print usage.

### Options

| Flag | Required | Description |
| --- | --- | --- |
| `-d`, `--dsl <file>` | Yes (unless `-s`) | Path to an `xsel2` DSL (`.dsl`) file |
| `-n`, `--name <scraper>` | No | Name of a specific scraper in the `.dsl` file. If omitted and the file defines one scraper, that scraper's result is printed; if multiple scrapers are defined, all are run and keyed by name |
| `-s`, `--selector <css>` | Yes (unless `-d`) | Quick single-selector extraction (`Select(selector, "matches").Text().Squish().Set("text")`) |
| `--html <file\|str\|->` | No | HTML input file, inline HTML string, or `-` for `stdin` (defaults to `stdin` when omitted) |
| `-c`, `--compact` | No | Emit single-line compact JSON instead of pretty-printed JSON |
| `--batch <files...>` | No | Process one or more HTML/XML files (mutually exclusive with `--html`) |
| `--ndjson` | No | Batch output: one compact JSON object `{"file":..., "result":...}` per line on `stdout` (default) |
| `--json-array` | No | Batch output: single JSON array `[{"file":..., "result":...}, ...]` on `stdout` |
| `--json-object` | No | Batch output: single JSON object keyed by file path on `stdout` |
| `--out-dir <dir>` | No | Batch output: write `<dir>/<filename>.json` for each input file |
| `-j`, `--threads <N>` | No | Worker thread count for `--batch` (default `1`; `0` = auto-detect hardware concurrency) |
| `--metrics` | No | Print JSON extraction metrics (`ExtractionMetrics`) to `stderr` |
| `--metrics-file <path>` | No | Write JSON extraction metrics to `<path>` |
| `--strict-js` | No | Fail visibly on `js_block` / `parse_js` degradation (prefix miss, unbalanced braces, depth overflow, or scan/token limit) |
| `--max-scan-bytes <N>` | No | Cap bytes scanned by `js_block` (`0` = unlimited) |
| `--max-digger-tokens <N>` | No | Cap tokens parsed by `parse_js` (`0` = unlimited) |
| `--js-timeout-ms <N>` | No | QuickJS script execution timeout in milliseconds (`0` = default) |
| `--js-memory-mb <N>` | No | QuickJS runtime memory limit in megabytes (`0` = default) |
| `--js-url <url>` | No | Set `window.location.href` / `document.URL` for QuickJS sessions |
| `--js-debug` | No | Enable JS debug tracing (calls, DOM mutations, missing accesses, console) |
| `--js-trace-file <path>` | No | Write JSON JS debug trace report to `<path>` |
| `--js-strict-missing` | No | Throw on missing JS property/method access |
| `--js-auto-stub-missing` | No | Auto-stub missing JS property/method access |
| `--js-mock <path=json>` | No | Mock a JS dotted path with a JSON value before script execution (repeatable) |
| `-h`, `--help` | No | Print usage and exit |

---

## Examples

### Single Input & Pipe Mode

```bash
# Quick inline HTML extraction
xsel2 -s "h1" --html "<html><body><h1>  Hello  </h1></body></html>" -c

# Run a named scraper from a .dsl file
xsel2 -d examples/product.dsl -n summary --html examples/sample.html

# Run all scrapers in a .dsl file (when -n is omitted)
xsel2 -d examples/metadata.dsl --html examples/metadata_sample.html

# Stream HTML from stdin (pipe mode)
cat examples/sample.html | xsel2 -d examples/product.dsl -n summary -c
```

### Batch & Multi-Threaded Batch

```bash
# NDJSON output (default) using 4 worker threads
xsel2 -d examples/product.dsl -n summary --batch examples/*.html -j 4

# Single JSON array with auto-detected thread count
xsel2 -s "h1" --batch examples/sample.html examples/marketplace_sample.html --json-array -j 0 -c

# Single JSON object keyed by file path
xsel2 -d examples/product.dsl --batch examples/sample.html examples/metadata_sample.html --json-object

# Write one .json file per input into out/
xsel2 -d examples/product.dsl -n summary --batch examples/*.html --out-dir out -j 0 -c
```

### Telemetry & JS Safety Limits

```bash
# Print ExtractionMetrics JSON to stderr
xsel2 -d examples/product.dsl -n summary --html examples/sample.html --metrics

# Write metrics to a file and fail visibly on JS digger degradation
xsel2 -d examples/product.dsl -n summary --html examples/sample.html --metrics-file metrics.json --strict-js

# Cap bytes scanned by js_block and tokens parsed by parse_js
xsel2 -d examples/js_json_and_csv.dsl --html examples/js_digger_json_csv_queries.html --max-scan-bytes 65536 --max-digger-tokens 4096
```

---

## Limitations

- **Local files & `stdin` only (no live HTTP)**: `xsel2` has no built-in HTTP client. Pipe fetched HTML via `stdin` (`curl -s URL | xsel2 ... -c`) or pass local files (`--html` / `--batch`).
- **Quick CSS mode (`-s`) scope**: `-s` only selects elements and extracts text or `-a` attributes; use `-d <file.dsl>` for regex, JS digger, QuickJS, XPath, JSON/CSV, or control-flow pipelines.
- **Digger vs. QuickJS**: `js_block` and `parse_js` do not execute JavaScript and enforce `MAX_PARSE_DEPTH = 512`; `exec_scripts` and `eval_js` execute JS inside sandboxed QuickJS (`XSEL_USE_QUICKJS=ON`) with offline `fetch` mocks (`js_mock_fetch`). Regex steps use `re2` (no lookahead/lookbehind/backreferences).

---

## Degradation Detection

Use `--strict-js`, `--metrics-file`, and safety caps in CI or batch jobs to fail fast or alert when upstream HTML/JS changes:

```bash
# Fail visibly on JS digger degradation and write 25-counter telemetry to metrics.json
xsel2 -d examples/product.dsl -n summary --batch pages/*.html -j 0 \
  --ndjson --strict-js --max-scan-bytes 65536 --max-digger-tokens 4096 \
  --metrics-file metrics.json
```

When `--strict-js` is set, the CLI also switches `ErrorPolicy` to `ThrowOnError` so any `js_block` / `parse_js` degradation (prefix miss, unbalanced braces, depth overflow, or scan/token cap hit) exits non-zero. For non-JS selector drift, monitor `selector_misses` vs. `selector_attempts` and `xpath_misses` / `xpath_errors` in `--metrics` / `--metrics-file`.
