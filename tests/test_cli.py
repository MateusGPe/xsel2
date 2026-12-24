import json
import os
from pathlib import Path
import subprocess
import pytest


REPO_ROOT = Path(os.environ.get("XSEL_SOURCE_DIR", Path(__file__).resolve().parent.parent))
DEFAULT_BIN = REPO_ROOT / "build" / "xsel2"
XSEL_BIN = Path(os.environ.get("XSEL_BIN", DEFAULT_BIN))
EXAMPLES_DIR = REPO_ROOT / "examples"


def run_cli(args, stdin_text=None):
    return subprocess.run(
        [str(XSEL_BIN), *args],
        input=stdin_text,
        text=True,
        capture_output=True,
        encoding="utf-8",
    )


# ── Help & Usage ─────────────────────────────────────────────────────────────

@pytest.mark.parametrize("flag", ["-h", "--help"])
def test_help_flags(flag):
    res = run_cli([flag])
    assert res.returncode == 0
    assert "xsel2" in res.stdout
    assert "Usage:" in res.stdout
    assert "--batch" in res.stdout


def test_help_short_circuits_other_args():
    res = run_cli(["--bogus", "-h"])
    assert res.returncode == 0
    assert "Usage:" in res.stdout


def test_no_args_prints_usage_and_fails():
    res = run_cli([])
    assert res.returncode == 1
    assert "Usage:" in res.stdout


# ── Single-input Selector & DSL ──────────────────────────────────────────────

def test_selector_compact_and_pretty():
    html = "<h1 class='title'>  Hello   World </h1>"
    compact = run_cli(["-s", "h1.title", "--html", html, "-c"])
    assert compact.returncode == 0
    lines = compact.stdout.strip().splitlines()
    assert len(lines) == 1
    assert json.loads(lines[0]) == {"matches": {"text": "Hello World"}}

    pretty = run_cli(["--selector", "h1.title", "--html", html])
    assert pretty.returncode == 0
    assert len(pretty.stdout.strip().splitlines()) > 1
    assert json.loads(pretty.stdout) == {"matches": {"text": "Hello World"}}


def test_selector_empty_or_no_match():
    res = run_cli(["-s", "div.missing", "--html", "<p>hi</p>", "-c"])
    assert res.returncode == 0
    assert json.loads(res.stdout) == {}

    empty = run_cli(["-s", "p", "--html", "", "-c"])
    assert empty.returncode == 0
    assert json.loads(empty.stdout) == {}


def test_html_from_file_stdin_and_explicit_dash():
    sample_html = EXAMPLES_DIR / "sample.html"
    dsl_file = EXAMPLES_DIR / "product.dsl"

    from_file = run_cli(["-d", str(dsl_file), "-n", "summary", "--html", str(sample_html), "-c"])
    from_implicit_stdin = run_cli(["-d", str(dsl_file), "--name", "summary", "-c"], stdin_text=sample_html.read_text(encoding="utf-8"))
    from_dash_stdin = run_cli(["-d", str(dsl_file), "-n", "summary", "--html", "-", "-c"], stdin_text=sample_html.read_text(encoding="utf-8"))

    assert from_file.returncode == 0
    assert from_implicit_stdin.returncode == 0
    assert from_dash_stdin.returncode == 0

    expected = json.loads(from_file.stdout)
    assert expected["title"] == "Mechanical Keyboard Pro"
    assert json.loads(from_implicit_stdin.stdout) == expected
    assert json.loads(from_dash_stdin.stdout) == expected


def test_utf8_unicode_html():
    html = "<html><body><h1>Café Résümé 🚀 日本語</h1></body></html>"
    res = run_cli(["-s", "h1", "--html", html, "-c"])
    assert res.returncode == 0
    assert json.loads(res.stdout) == {"matches": {"text": "Café Résümé 🚀 日本語"}}


def test_dsl_multi_scraper_all_and_named():
    meta_dsl = EXAMPLES_DIR / "metadata.dsl"
    meta_html = EXAMPLES_DIR / "metadata_sample.html"

    all_res = run_cli(["-d", str(meta_dsl), "--html", str(meta_html), "-c"])
    assert all_res.returncode == 0
    all_data = json.loads(all_res.stdout)
    assert "metadata" in all_data
    assert "metadata_summary" in all_data

    named_res = run_cli(["-d", str(meta_dsl), "-n", "metadata_summary", "--html", str(meta_html), "-c"])
    assert named_res.returncode == 0
    assert json.loads(named_res.stdout) == all_data["metadata_summary"]


def test_eval_inline_dsl():
    html = "<html><body><h1>  Hello   World </h1><p class='price'>$19.99</p></body></html>"

    # Explicit scraper block with -e
    res = run_cli([
        "-e", 'item = Scraper().select("h1").text().squish().set("title").select(".price").text().set("price")',
        "--html", html,
        "-c",
    ])
    assert res.returncode == 0
    assert json.loads(res.stdout) == {"title": "Hello World", "price": "$19.99"}

    # Named scraper with leading-dot shorthand, --eval, and stdin HTML
    res_implicit = run_cli(
        ["--eval", 's = .select("h1").text().squish().set("title")', "-c"],
        stdin_text=html,
    )
    assert res_implicit.returncode == 0
    assert json.loads(res_implicit.stdout) == {"title": "Hello World"}

    # Multiple scrapers with -e and -n
    multi_dsl = 'a = Scraper().select("h1").text().squish().set("h1")\nb = Scraper().select(".price").text().set("p")'
    res_all = run_cli(["-e", multi_dsl, "--html", html, "-c"])
    assert res_all.returncode == 0
    assert json.loads(res_all.stdout) == {"a": {"h1": "Hello World"}, "b": {"p": "$19.99"}}

    res_named = run_cli(["-e", multi_dsl, "-n", "b", "--html", html, "-c"])
    assert res_named.returncode == 0
    assert json.loads(res_named.stdout) == {"p": "$19.99"}


@pytest.mark.parametrize(
    "scraper_name,check",
    [
        ("dom_and_text", lambda d: "hero" in d and "items" in d),
        ("urls_dates_unicode", lambda d: "link" in d and d["text_norm"]["slug"] == "cafe-resume-mechanical-gear"),
        ("algorithms_and_matching", lambda d: "regex_and_ac" in d and "fuzzy" in d),
        ("types_tables_and_dict", lambda d: "products" in d and "page_meta" in d),
        ("serialization", lambda d: "zipped" in d and "csv" in d),
        ("json_transforms", lambda d: isinstance(d, list) and "xsel2 Showcase" in d),
        ("debug_trace", lambda d: isinstance(d, dict) and len(d) >= 1),
    ],
)
def test_all_steps_showcase_individual_scrapers(scraper_name, check):
    dsl_file = EXAMPLES_DIR / "all_steps_showcase.dsl"
    html_file = EXAMPLES_DIR / "all_steps_showcase.html"
    res = run_cli(["-d", str(dsl_file), "-n", scraper_name, "--html", str(html_file), "-c"])
    assert res.returncode == 0
    data = json.loads(res.stdout)
    assert check(data)


# ── Batch Mode & Concurrency ─────────────────────────────────────────────────

def test_batch_ndjson_default_and_explicit(tmp_path):
    f1 = tmp_path / "a.html"
    f2 = tmp_path / "b.html"
    f1.write_text("<h1>Alpha</h1>", encoding="utf-8")
    f2.write_text("<h1>Beta</h1>", encoding="utf-8")

    for extra in ([], ["--ndjson"]):
        res = run_cli(["-s", "h1", "--batch", str(f1), str(f2), *extra])
        assert res.returncode == 0
        lines = [json.loads(line) for line in res.stdout.strip().splitlines()]
        assert len(lines) == 2
        assert lines[0] == {"file": str(f1), "result": {"matches": {"text": "Alpha"}}}
        assert lines[1] == {"file": str(f2), "result": {"matches": {"text": "Beta"}}}


def test_batch_json_array_and_object(tmp_path):
    f1 = tmp_path / "one.html"
    f2 = tmp_path / "two.html"
    f1.write_text("<h1>One</h1>", encoding="utf-8")
    f2.write_text("<h1>Two</h1>", encoding="utf-8")

    arr_res = run_cli(["-s", "h1", "--batch", str(f1), str(f2), "--json-array", "-c"])
    assert arr_res.returncode == 0
    arr = json.loads(arr_res.stdout)
    assert arr == [
        {"file": str(f1), "result": {"matches": {"text": "One"}}},
        {"file": str(f2), "result": {"matches": {"text": "Two"}}},
    ]

    obj_res = run_cli(["-s", "h1", "--batch", str(f1), str(f2), "--json-object", "-c"])
    assert obj_res.returncode == 0
    obj = json.loads(obj_res.stdout)
    assert obj == {
        str(f1): {"matches": {"text": "One"}},
        str(f2): {"matches": {"text": "Two"}},
    }


def test_batch_out_dir_creates_nested_dirs(tmp_path):
    f1 = tmp_path / "first.html"
    f2 = tmp_path / "second.html"
    f1.write_text("<h1>First</h1>", encoding="utf-8")
    f2.write_text("<h1>Second</h1>", encoding="utf-8")
    out_dir = tmp_path / "nested" / "outputs"

    res = run_cli(["-s", "h1", "--batch", str(f1), str(f2), "--out-dir", str(out_dir), "-c"])
    assert res.returncode == 0
    assert (out_dir / "first.html.json").is_file()
    assert (out_dir / "second.html.json").is_file()
    assert json.loads((out_dir / "first.html.json").read_text(encoding="utf-8")) == {"matches": {"text": "First"}}
    assert json.loads((out_dir / "second.html.json").read_text(encoding="utf-8")) == {"matches": {"text": "Second"}}


def test_batch_multithreaded_deterministic_order(tmp_path):
    files = []
    for i in range(12):
        p = tmp_path / f"doc_{i:02d}.html"
        p.write_text(f"<h1>Item {i}</h1>", encoding="utf-8")
        files.append(str(p))

    res = run_cli(["-s", "h1", "--batch", *files, "--threads", "4", "--json-array", "-c"])
    assert res.returncode == 0
    arr = json.loads(res.stdout)
    assert len(arr) == 12
    for i, item in enumerate(arr):
        assert item["file"] == files[i]
        assert item["result"] == {"matches": {"text": f"Item {i}"}}


# ── Batch Partial Failures ───────────────────────────────────────────────────

def test_batch_partial_failure_all_formats(tmp_path):
    good = tmp_path / "good.html"
    good.write_text("<h1>OK</h1>", encoding="utf-8")
    missing = tmp_path / "missing.html"

    # ndjson
    nd = run_cli(["-s", "h1", "--batch", str(good), str(missing), "--ndjson"])
    assert nd.returncode == 1
    nd_lines = [json.loads(line) for line in nd.stdout.strip().splitlines()]
    assert nd_lines[0] == {"file": str(good), "result": {"matches": {"text": "OK"}}}
    assert nd_lines[1]["file"] == str(missing)
    assert "Cannot open file" in nd_lines[1]["error"]

    # json-array
    arr_res = run_cli(["-s", "h1", "--batch", str(good), str(missing), "--json-array", "-c"])
    assert arr_res.returncode == 1
    arr = json.loads(arr_res.stdout)
    assert arr[0] == {"file": str(good), "result": {"matches": {"text": "OK"}}}
    assert "Cannot open file" in arr[1]["error"]

    # json-object
    obj_res = run_cli(["-s", "h1", "--batch", str(good), str(missing), "--json-object", "-c"])
    assert obj_res.returncode == 1
    obj = json.loads(obj_res.stdout)
    assert obj[str(good)] == {"matches": {"text": "OK"}}
    assert "Cannot open file" in obj[str(missing)]["error"]

    # out-dir
    out_dir = tmp_path / "out"
    od_res = run_cli(["-s", "h1", "--batch", str(good), str(missing), "--out-dir", str(out_dir), "-c"])
    assert od_res.returncode == 1
    assert (out_dir / "good.html.json").is_file()
    assert not (out_dir / "missing.html.json").exists()
    assert f"Error [{missing}]:" in od_res.stderr


# ── Negative & Diagnostic Error Cases ────────────────────────────────────────

@pytest.mark.parametrize(
    "args,expected_err",
    [
        (["-d"], "Missing value for flag: -d"),
        (["--dsl"], "Missing value for flag: --dsl"),
        (["-e"], "Missing value for flag: -e"),
        (["--eval"], "Missing value for flag: --eval"),
        (["-n"], "Missing value for flag: -n"),
        (["-s"], "Missing value for flag: -s"),
        (["--html"], "Missing value for flag: --html"),
        (["-s", "h1", "--batch", "a.html", "--out-dir"], "Missing value for flag: --out-dir"),
        (["-s", "h1", "--batch", "a.html", "-j"], "Missing value for flag: -j"),
        (["-s", "h1", "--html", "<p>hi</p>", "--bogus"], "Unknown flag: --bogus"),
        (["--html", "<p>hi</p>"], "--dsl (-d), --eval (-e), or --selector (-s) is required."),
        (["-d", str(EXAMPLES_DIR / "product.dsl"), "-s", "h1", "--html", "<p>hi</p>"], "--dsl, --eval, and --selector are mutually exclusive."),
        (["-d", str(EXAMPLES_DIR / "product.dsl"), "-e", 's = .select("h1").text().set("h1")', "--html", "<p>hi</p>"], "--dsl, --eval, and --selector are mutually exclusive."),
        (["-e", 's = .select("h1").text().set("h1")', "-s", "h1", "--html", "<p>hi</p>"], "--dsl, --eval, and --selector are mutually exclusive."),
        (["-e", "", "--html", "<p>hi</p>"], "No scrapers found in DSL."),
        (["-s", "h1", "--html", "<p>hi</p>", "--batch", str(EXAMPLES_DIR / "sample.html")], "--html and --batch are mutually exclusive."),
        (["-s", "h1", "--batch"], "--batch requires at least one input file."),
        (["-s", "h1", "--json-array"], "Batch output/thread flags require --batch."),
        (["-s", "h1", "-j", "2"], "Batch output/thread flags require --batch."),
        (["-s", "h1", "--batch", str(EXAMPLES_DIR / "sample.html"), "--ndjson", "--json-array"], "Conflicting batch output format flag: --json-array"),
        (["-s", "h1", "--batch", str(EXAMPLES_DIR / "sample.html"), "--out-dir", "out", "--json-object"], "Conflicting batch output format flag: --json-object"),
        (["-s", "h1", "--batch", str(EXAMPLES_DIR / "sample.html"), "-j", "-1"], "Invalid non-negative integer for -j: -1"),
        (["-s", "h1", "--batch", str(EXAMPLES_DIR / "sample.html"), "--threads", "abc"], "Invalid non-negative integer for --threads: abc"),
        (["-s", "h1", "--batch", str(EXAMPLES_DIR / "sample.html"), "-j", "1.5"], "Invalid non-negative integer for -j: 1.5"),
        (["-d", str(EXAMPLES_DIR / "product.dsl"), "-n", "nonexistent", "--html", "<p>hi</p>"], "Scraper 'nonexistent' not found."),
    ],
)
def test_invalid_cli_args_stderr(args, expected_err):
    res = run_cli(args)
    assert res.returncode == 1
    assert expected_err in res.stderr


def test_empty_dsl_file_errors(tmp_path):
    empty_dsl = tmp_path / "empty.dsl"
    empty_dsl.write_text("// only comments\n", encoding="utf-8")
    res = run_cli(["-d", str(empty_dsl), "--html", "<p>hi</p>"])
    assert res.returncode == 1
    assert "No scrapers found in DSL file." in res.stderr


def test_product_dsl_runs_via_cli():
    dsl = REPO_ROOT / "examples" / "product.dsl"
    html = "<html><body><h1 class='product-title'>  Widget  </h1><span class='price' data-currency='USD'>$19.99</span></body></html>"
    res = run_cli(["-d", str(dsl), "--html", html, "-c"])
    assert res.returncode == 0
    parsed = json.loads(res.stdout)
    assert parsed["product"]["title"] == "Widget"
    assert parsed["product"]["price"] == "19.99"
    assert parsed["product"]["currency"] == "USD"


# ── Additional edge cases: stdin, bad DSL/selectors, threading ───────────────

def test_empty_stdin_yields_no_matches():
    res = run_cli(["-s", "h1", "-c"], stdin_text="")
    assert res.returncode == 0
    assert json.loads(res.stdout) == {}


def test_malformed_html_on_stdin_does_not_crash():
    res = run_cli(["-s", "p", "-c"], stdin_text="<div><p>unclosed <b>bold")
    assert res.returncode == 0
    data = json.loads(res.stdout)
    assert "unclosed" in data["matches"]["text"]


def test_large_stdin_pipe(tmp_path):
    body = "".join(f"<li>{i}</li>" for i in range(50000))
    res = run_cli(["-s", "li", "-c"], stdin_text=f"<ul>{body}</ul>")
    assert res.returncode == 0
    data = json.loads(res.stdout)
    assert len(data["matches"]) == 50000


def test_invalid_selector_reports_error():
    res = run_cli(["-s", "div[", "--html", "<div></div>"])
    assert res.returncode == 1
    assert "Error:" in res.stderr


def test_missing_dsl_file_and_syntax_error(tmp_path):
    res = run_cli(["-d", str(tmp_path / "nope.dsl"), "--html", "<p>x</p>"])
    assert res.returncode == 1
    assert "Failed to open DSL file" in res.stderr

    bad = tmp_path / "bad.dsl"
    bad.write_text('s = Scraper().select("unterminated);\n', encoding="utf-8")
    res = run_cli(["-d", str(bad), "--html", "<p>x</p>"])
    assert res.returncode == 1
    assert "Error:" in res.stderr

    unknown = tmp_path / "unknown.dsl"
    unknown.write_text("s = Scraper().no_such_step();\n", encoding="utf-8")
    res = run_cli(["-d", str(unknown), "--html", "<p>x</p>"])
    assert res.returncode == 1
    assert "no_such_step" in res.stderr


def test_batch_all_files_missing_with_threads(tmp_path):
    files = [str(tmp_path / f"missing_{i}.html") for i in range(8)]
    res = run_cli(["-s", "h1", "--batch", *files, "-j", "4", "--json-array", "-c"])
    assert res.returncode == 1
    arr = json.loads(res.stdout)
    assert [item["file"] for item in arr] == files
    assert all("Cannot open file" in item["error"] for item in arr)


def test_batch_threads_zero_and_more_threads_than_files(tmp_path):
    files = []
    for i in range(3):
        p = tmp_path / f"d{i}.html"
        p.write_text(f"<h1>{i}</h1>", encoding="utf-8")
        files.append(str(p))
    for threads in ("0", "16"):
        res = run_cli(["-s", "h1", "--batch", *files, "-j", threads, "--json-array", "-c"])
        assert res.returncode == 0, res.stderr
        arr = json.loads(res.stdout)
        assert [item["file"] for item in arr] == files
        assert [item["result"]["matches"]["text"] for item in arr] == ["0", "1", "2"]


def test_batch_mixed_corrupt_and_valid_files_threaded(tmp_path):
    good = tmp_path / "good.html"
    good.write_text("<h1>OK</h1>", encoding="utf-8")
    binary = tmp_path / "binary.html"
    binary.write_bytes(b"\xff\xfe\x00<h1>\xc3</h1>\x00")
    empty = tmp_path / "empty.html"
    empty.write_bytes(b"")
    files = [str(good), str(binary), str(empty), str(good)]
    res = subprocess.run(
        [str(XSEL_BIN), "-s", "h1", "--batch", *files, "-j", "3", "--json-array", "-c"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
        check=False,
    )
    assert res.returncode == 0, res.stderr
    arr = json.loads(res.stdout)
    assert [item["file"] for item in arr] == files
    assert arr[0]["result"] == {"matches": {"text": "OK"}}
    assert "result" in arr[1]
    assert arr[2]["result"] == {}
    assert arr[3]["result"] == {"matches": {"text": "OK"}}


def test_batch_directory_argument_is_reported_as_error(tmp_path):
    res = run_cli(["-s", "h1", "--batch", str(tmp_path), "--ndjson"])
    assert res.returncode == 1
    line = json.loads(res.stdout.strip().splitlines()[0])
    assert line["file"] == str(tmp_path)
    assert "error" in line


def test_cli_pretty_batch_outdir_errors_dsl_batch_and_flag_validation(tmp_path):
    f1 = tmp_path / "a.html"
    f1.write_text("<h1>One</h1>", encoding="utf-8")
    sub = tmp_path / "sub"
    sub.mkdir()
    f2 = sub / "a.html"
    f2.write_text("<h1>Two</h1>", encoding="utf-8")

    # Pretty-printed --json-array and --json-object without -c
    res_arr = run_cli(["-s", "h1", "--batch", str(f1), "--json-array"])
    assert res_arr.returncode == 0
    assert "\n" in res_arr.stdout
    assert json.loads(res_arr.stdout)[0]["result"]["matches"]["text"] == "One"

    res_obj = run_cli(["-s", "h1", "--batch", str(f1), "--json-object"])
    assert res_obj.returncode == 0
    assert "\n" in res_obj.stdout
    assert json.loads(res_obj.stdout)[str(f1)]["matches"]["text"] == "One"

    # Pretty-printed --out-dir + basename collision overwrite
    out_dir = tmp_path / "out"
    res_od = run_cli(["-s", "h1", "--batch", str(f1), str(f2), "--out-dir", str(out_dir)])
    assert res_od.returncode == 0
    written = (out_dir / "a.html.json").read_text(encoding="utf-8")
    assert "\n" in written
    assert json.loads(written)["matches"]["text"] == "Two"

    # --out-dir pointing to an existing regular file
    reg = tmp_path / "not_a_dir"
    reg.write_text("x", encoding="utf-8")
    res_reg = run_cli(["-s", "h1", "--batch", str(f1), "--out-dir", str(reg)])
    assert res_reg.returncode == 1

    # --batch with -d / --dsl (single & multi scraper)
    dsl_single = tmp_path / "single.dsl"
    dsl_single.write_text("main = Scraper().select('h1').text().set('t')\n", encoding="utf-8")
    res_s = run_cli(["-d", str(dsl_single), "--html", str(f1), "-c"])
    assert res_s.returncode == 0
    assert json.loads(res_s.stdout) == {"t": "One"}

    res_bs = run_cli(["-d", str(dsl_single), "--batch", str(f1), "--json-array", "-c"])
    assert res_bs.returncode == 0
    assert json.loads(res_bs.stdout)[0]["result"] == {"t": "One"}

    dsl_multi = tmp_path / "multi.dsl"
    dsl_multi.write_text(
        "s1 = Scraper().select('h1').text().set('t')\n"
        "s2 = Scraper().select('h1').text().upper().set('u')\n",
        encoding="utf-8",
    )
    res_bm = run_cli(["-d", str(dsl_multi), "--batch", str(f1), "--json-array", "-c"])
    assert res_bm.returncode == 0
    assert json.loads(res_bm.stdout)[0]["result"] == {"s1": {"t": "One"}, "s2": {"u": "ONE"}}

    # Missing flag values, invalid ints, non-batch flags, conflicting format flags, --html <dir>, --html ""
    for bad_args in [
        ["--name"],
        ["--selector"],
        ["--threads"],
        ["-s", "h1", "-j", "99999999999999999999"],
        ["-s", "h1", "-j", ""],
        ["-s", "h1", "-j", " 2"],
        ["-s", "h1", "--ndjson"],
        ["-s", "h1", "--json-object"],
        ["-s", "h1", "--out-dir", str(out_dir)],
        ["-s", "h1", "-j", "0"],
        ["-s", "h1", "--batch", str(f1), "--ndjson", "--json-object"],
        ["-s", "h1", "--batch", str(f1), "--json-array", "--json-object"],
        ["-s", "h1", "--batch", str(f1), "--ndjson", "--out-dir", str(out_dir)],
        ["-s", "h1", "--html", str(tmp_path)],
    ]:
        r = run_cli(bad_args)
        assert r.returncode == 1, f"Expected failure for {bad_args}"

    # -n with -s is ignored; --html "" -> {}; --html nonexistent.html -> inline fallback
    assert run_cli(["-s", "h1", "-n", "ignored", "--html", "<h1>A</h1>", "-c"]).returncode == 0
    assert json.loads(run_cli(["-s", "h1", "--html", "", "-c"]).stdout) == {}
    assert run_cli(["-s", "h1", "--html", "nonexistent.html", "-c"]).returncode == 0


def test_cli_metrics_and_strict_js(tmp_path):
    dsl_file = tmp_path / "state.dsl"
    dsl_file.write_text(
        's = Scraper() | $("script") { text | js_block("window.__S__ =") | parse_js("s") };\n',
        encoding="utf-8",
    )
    html_ok = "<script>window.__S__ = {x: 42};</script>"
    metrics_file = tmp_path / "metrics.json"

    res = run_cli([
        "-d", str(dsl_file),
        "--html", html_ok,
        "-c",
        "--metrics",
        "--metrics-file", str(metrics_file),
    ])
    assert res.returncode == 0
    assert json.loads(res.stdout) == {"s": {"x": 42}}
    stderr_metrics = json.loads(res.stderr.strip().splitlines()[-1])
    assert stderr_metrics["js_block_hits"] == 1
    assert stderr_metrics["bytes_scanned"] > 0
    assert json.loads(metrics_file.read_text(encoding="utf-8"))["js_block_hits"] == 1

    # --strict-js fails visibly when marker shifts
    fail_res = run_cli([
        "-d", str(dsl_file),
        "--html", "<script>var shifted = {x: 42};</script>",
        "--strict-js",
    ])
    assert fail_res.returncode != 0
    assert "prefix not found" in fail_res.stderr



def test_cli_tdd_edge_cases(tmp_path):
    # 1. --metrics JSON output includes expected keys on empty stdin
    res = run_cli(["-s", "h1", "--metrics"], stdin_text="")
    assert res.returncode == 0
    assert res.stdout.strip() == "{}"
    metrics = json.loads(res.stderr.strip().splitlines()[-1])
    assert "bytes_scanned" in metrics
    assert "step_errors" in metrics

    # 2. Stdin with UTF-8 BOM parses cleanly
    bom_html = "\ufeff<html><body><h1>BOM Title</h1></body></html>"
    res_bom = run_cli(["-s", "h1"], stdin_text=bom_html)
    assert res_bom.returncode == 0
    assert json.loads(res_bom.stdout)["matches"]["text"] == "BOM Title"

    # 3. --batch with --out-dir creates formatted JSON files
    in_file = tmp_path / "sample.html"
    in_file.write_text("<h1>Hello</h1>", encoding="utf-8")
    out_dir = tmp_path / "out"
    res_batch = run_cli(["-s", "h1", "--batch", str(in_file), "--out-dir", str(out_dir)])
    assert res_batch.returncode == 0
    out_json = out_dir / "sample.html.json"
    assert out_json.exists()
    assert "\n" in out_json.read_text(encoding="utf-8")
    assert json.loads(out_json.read_text(encoding="utf-8"))["matches"]["text"] == "Hello"


def _has_quickjs(tmp_path) -> bool:
    dsl_file = tmp_path / "_qjs_probe.dsl"
    dsl_file.write_text('s = Scraper() | eval_js("1+1", "v")\n', encoding="utf-8")
    probe = subprocess.run(
        [str(XSEL_BIN), "-d", str(dsl_file), "--html", "<p/>", "--strict-js"],
        capture_output=True,
        text=True,
        encoding="utf-8",
    )
    return probe.returncode == 0


def test_cli_js_debug_and_mock(tmp_path):
    if not _has_quickjs(tmp_path):
        pytest.skip("Built without QuickJS (XSEL_USE_QUICKJS=OFF)")
    dsl_file = tmp_path / "js_debug.dsl"
    dsl_file.write_text(
        's = Scraper() | exec_scripts("script") | eval_js("navigator.userAgent", "ua")\n',
        encoding="utf-8",
    )
    html = (
        '<html><body><div id="a">x</div>'
        '<script>document.getElementById("a").setAttribute("data-x", "1");'
        'console.log("cli"); const c = window.chrome;</script>'
        '</body></html>'
    )
    trace_file = tmp_path / "trace.json"
    res = run_cli([
        "-d", str(dsl_file),
        "--html", html,
        "--js-debug",
        "--js-mock", 'navigator.userAgent="CliBot/1.0"',
        "--js-trace-file", str(trace_file),
    ])
    assert res.returncode == 0
    out = json.loads(res.stdout)
    assert out["ua"] == "CliBot/1.0"
    assert trace_file.exists()
    trace = json.loads(trace_file.read_text(encoding="utf-8"))
    assert len(trace["mutations"]) == 1
    assert len(trace["console_logs"]) == 1
    assert any(m["property"] == "chrome" for m in trace["missing_accesses"])

    strict_res = run_cli([
        "-d", str(dsl_file),
        "--html", html,
        "--js-strict-missing",
        "--strict-js",
    ])
    assert strict_res.returncode != 0


def test_cli_js_detect_mocks_and_state_file(tmp_path):
    if not _has_quickjs(tmp_path):
        pytest.skip("Built without QuickJS (XSEL_USE_QUICKJS=OFF)")
    dsl_file = tmp_path / "detect_mocks.dsl"
    dsl_file.write_text(
        's = Scraper() | exec_scripts("script") | js_shim_state("shim")\n',
        encoding="utf-8",
    )
    html = (
        '<html><body><script>'
        'const x = window.missingCfg.token;'
        'localStorage.setItem("k", "v");'
        'document.cookie = "c=1";'
        'fetch("https://api.example.com/items").catch(() => {});'
        '</script></body></html>'
    )
    state_file = tmp_path / "state.json"
    res = run_cli([
        "-d", str(dsl_file),
        "--html", html,
        "--js-detect-mocks",
        "--js-shim-state",
        "--js-state-file", str(state_file),
    ])
    assert res.returncode == 0
    out = json.loads(res.stdout)
    assert out["shim"]["local_storage"]["k"] == "v"
    assert state_file.exists()
    state = json.loads(state_file.read_text(encoding="utf-8"))
    assert state["local_storage"]["k"] == "v"
    assert state["cookies"]["c"] == "1"
    assert "needed_mocks" in res.stderr or "js_mock" in res.stderr


def test_cli_batch_metrics_and_js_debug(tmp_path):
    if not _has_quickjs(tmp_path):
        pytest.skip("Built without QuickJS (XSEL_USE_QUICKJS=OFF)")
    dsl_file = tmp_path / "batch_js.dsl"
    dsl_file.write_text(
        's = Scraper() | exec_scripts("script") | $("h1") | text() -> "title"\n',
        encoding="utf-8",
    )
    f1 = tmp_path / "a.html"
    f2 = tmp_path / "b.html"
    missing = tmp_path / "missing.html"
    f1.write_text("<html><body><h1>A</h1><script>console.log('1')</script></body></html>", encoding="utf-8")
    f2.write_text("<html><body><h1>B</h1><script>console.log('2')</script></body></html>", encoding="utf-8")

    metrics_file = tmp_path / "metrics.json"
    trace_file = tmp_path / "batch_trace.json"
    res = run_cli([
        "-d", str(dsl_file),
        "--batch", str(f1), str(missing), str(f2),
        "-j", "1",
        "--metrics-file", str(metrics_file),
        "--js-debug",
        "--js-trace-file", str(trace_file),
    ])
    assert res.returncode != 0  # missing.html causes non-zero exit
    m = json.loads(metrics_file.read_text(encoding="utf-8"))
    # Only 2 valid files ran -> selector_attempts must be 2 (not 3 or quadratic)
    assert m["selector_attempts"] == 2
    assert trace_file.exists()
    trace = json.loads(trace_file.read_text(encoding="utf-8"))
    assert len(trace["console_logs"]) == 2


# ── WARC Support ─────────────────────────────────────────────────────────────

def _make_warc_record(warc_type: str, target_uri: str, content_type: str, payload: bytes, record_id: str) -> bytes:
    header = (
        f"WARC/1.0\r\n"
        f"WARC-Type: {warc_type}\r\n"
        f"WARC-Record-ID: {record_id}\r\n"
        f"WARC-Date: 2026-01-01T00:00:00Z\r\n"
        + (f"WARC-Target-URI: {target_uri}\r\n" if target_uri else "")
        + f"Content-Type: {content_type}\r\n"
        f"Content-Length: {len(payload)}\r\n"
        f"\r\n"
    ).encode("utf-8")
    return header + payload + b"\r\n\r\n"


def _build_sample_warc() -> bytes:
    r0 = _make_warc_record("warcinfo", "", "application/warc-fields", b"software: xsel2\r\n", "<urn:uuid:0>")
    r1 = _make_warc_record(
        "response",
        "https://example.com/a",
        "application/http; msgtype=response",
        b"HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n\r\n<html><h1>Alpha</h1></html>",
        "<urn:uuid:1>",
    )
    r2 = _make_warc_record(
        "response",
        "https://other.org/b",
        "application/http; msgtype=response",
        b"HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n<html><h1>Missing</h1></html>",
        "<urn:uuid:2>",
    )
    r3 = _make_warc_record(
        "response",
        "https://example.com/c",
        "application/http; msgtype=response",
        b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<html><h1>Gamma</h1></html>",
        "<urn:uuid:3>",
    )
    return r0 + r1 + r2 + r3


def test_cli_warc_ndjson_and_gzip_multithread(tmp_path):
    import gzip

    warc_bytes = _build_sample_warc()
    warc_path = tmp_path / "sample.warc"
    warc_gz_path = tmp_path / "sample.warc.gz"
    warc_path.write_bytes(warc_bytes)
    warc_gz_path.write_bytes(gzip.compress(warc_bytes))

    res = run_cli(["-s", "h1", "--warc", str(warc_path)])
    assert res.returncode == 0
    rows = [json.loads(line) for line in res.stdout.strip().splitlines()]
    assert len(rows) == 2
    assert rows[0]["url"] == "https://example.com/a"
    assert rows[0]["status"] == 200
    assert rows[0]["content_type"] == "text/html"
    assert rows[0]["result"] == {"matches": {"text": "Alpha"}}
    assert rows[1]["url"] == "https://example.com/c"
    assert rows[1]["result"] == {"matches": {"text": "Gamma"}}

    res_gz = run_cli(["-s", "h1", "--warc", str(warc_gz_path), "--json-array", "-j", "2"])
    assert res_gz.returncode == 0
    arr = json.loads(res_gz.stdout)
    assert len(arr) == 2
    assert {r["result"]["matches"]["text"] for r in arr} == {"Alpha", "Gamma"}


def test_cli_warc_filters_and_stdin(tmp_path):
    warc_bytes = _build_sample_warc()
    res = subprocess.run(
        [str(XSEL_BIN), "-s", "h1", "--warc", "-", "--warc-status", "200,404", "--warc-host", "other.org"],
        input=warc_bytes,
        capture_output=True,
    )
    assert res.returncode == 0
    rows = [json.loads(line) for line in res.stdout.decode("utf-8").strip().splitlines()]
    assert len(rows) == 1
    assert rows[0]["url"] == "https://other.org/b"
    assert rows[0]["status"] == 404


def test_cli_warc_strict_error_on_malformed(tmp_path):
    bad_warc = tmp_path / "bad.warc"
    bad_warc.write_bytes(b"NOT_A_WARC_HEADER\r\n\r\n")
    res = run_cli(["-s", "h1", "--warc", str(bad_warc), "--strict-warc"])
    assert res.returncode != 0


def test_cli_pack_warc_files_and_ndjson_roundtrip(tmp_path):
    import zipfile

    site_dir = tmp_path / "site"
    site_dir.mkdir()
    (site_dir / "a.html").write_text("<html><body><h1>PackedA</h1></body></html>", encoding="utf-8")

    out_gz = tmp_path / "packed.warc.gz"
    res_pack = run_cli([
        "--pack-warc", str(out_gz),
        "--pack-inputs", str(site_dir),
        "--pack-base-url", "https://pack.test/",
    ])
    assert res_pack.returncode == 0, res_pack.stderr

    res_read = run_cli(["-s", "h1", "--warc", str(out_gz)])
    assert res_read.returncode == 0, res_read.stderr
    row = json.loads(res_read.stdout.strip())
    assert row["url"] == "https://pack.test/a.html"
    assert row["result"]["matches"]["text"] == "PackedA"

    # NDJSON manifest via stdin
    out_nd = tmp_path / "ndjson.warc"
    ndjson_in = json.dumps({
        "url": "https://nd.test/1",
        "status": 200,
        "headers": {"Content-Type": "text/html"},
        "body": "<html><body><h1>ND1</h1></body></html>",
    }) + "\n"
    res_nd = subprocess.run(
        [str(XSEL_BIN), "--pack-warc", str(out_nd), "--pack-ndjson", "-"],
        input=ndjson_in.encode("utf-8"),
        capture_output=True,
    )
    assert res_nd.returncode == 0, res_nd.stderr

    res_nd_read = run_cli(["-s", "h1", "--warc", str(out_nd)])
    assert res_nd_read.returncode == 0, res_nd_read.stderr
    row_nd = json.loads(res_nd_read.stdout.strip())
    assert row_nd["url"] == "https://nd.test/1"
    assert row_nd["result"]["matches"]["text"] == "ND1"

    # WACZ reading via --warc
    wacz_path = tmp_path / "bundle.wacz"
    with zipfile.ZipFile(wacz_path, "w") as zf:
        zf.writestr("datapackage.json", json.dumps({"title": "CLIBundle"}))
        zf.write(out_gz, "archive/01.warc.gz")
        zf.write(out_nd, "archive/02.warc")

    res_wacz = run_cli(["-s", "h1", "--warc", str(wacz_path), "--json-array"])
    assert res_wacz.returncode == 0, res_wacz.stderr
    arr = json.loads(res_wacz.stdout)
    assert {r["result"]["matches"]["text"] for r in arr} == {"PackedA", "ND1"}


def test_large_size_flags_accept_64bit_values():
    # > 2 GiB (INT_MAX) should be accepted for size_t flags without int overflow
    res = run_cli([
        "-s", "h1",
        "--html", "<h1>BigLimit</h1>",
        "--max-scan-bytes", "4294967296",
        "--warc-max-record-bytes", "4294967296",
    ])
    assert res.returncode == 0, res.stderr
    assert json.loads(res.stdout) == {"matches": {"text": "BigLimit"}}

    bad = run_cli([
        "-s", "h1",
        "--html", "<h1>Bad</h1>",
        "--max-scan-bytes", "-5",
    ])
    assert bad.returncode != 0
    assert "Invalid non-negative integer" in bad.stderr


def test_cli_hardening_outdir_empty_pack_conflict_and_html_dash_h(tmp_path):
    f1 = tmp_path / "item.html"
    f1.write_text("<h1>First</h1>", encoding="utf-8")

    # 1. Empty --out-dir must be rejected
    res_empty_od = run_cli(["-s", "h1", "--batch", str(f1), "--out-dir", ""])
    assert res_empty_od.returncode == 1

    # 2. --pack-warc combined with --selector must be rejected
    res_pack = run_cli(["--pack-warc", str(tmp_path / "out.warc"), "-s", "h1"])
    assert res_pack.returncode == 1

    # 3. --html "-h" must be treated as HTML value, not --help
    res_h = run_cli(["-s", "p", "--html", "<p>-h</p>"])
    assert res_h.returncode == 0
    res_h2 = run_cli(["-s", "body", "--html", "-h"])
    assert res_h2.returncode == 0
    assert json.loads(res_h2.stdout)["matches"]["text"] == "-h"


def test_cli_flag_validation_matrix_and_js_options(tmp_path):
    # Unknown flag
    res = run_cli(["--totally-unknown-flag"])
    assert res.returncode == 1
    assert "Unknown flag" in res.stderr

    # Mutually exclusive modes
    res = run_cli(["-s", "h1", "-e", "Scraper().select('h1')"])
    assert res.returncode == 1
    assert "mutually exclusive" in res.stderr

    # Missing mode
    res = run_cli(["--html", "<h1>x</h1>"])
    assert res.returncode == 1
    assert "required" in res.stderr

    # --html + --batch / --html + --warc / --batch + --warc conflicts
    res = run_cli(["-s", "h1", "--html", "<h1>x</h1>", "--batch", "a.html"])
    assert res.returncode == 1
    res = run_cli(["-s", "h1", "--html", "<h1>x</h1>", "--warc", "a.warc"])
    assert res.returncode == 1
    res = run_cli(["-s", "h1", "--batch", "a.html", "--warc", "a.warc"])
    assert res.returncode == 1

    # Empty --batch / --warc lists
    res = run_cli(["-s", "h1", "--batch"])
    assert res.returncode == 1
    res = run_cli(["-s", "h1", "--warc"])
    assert res.returncode == 1

    # Batch output flag without --batch/--warc
    res = run_cli(["-s", "h1", "--html", "<h1>x</h1>", "--ndjson"])
    assert res.returncode == 1

    # Invalid --js-mock format
    res = run_cli(["-s", "h1", "--html", "<h1>x</h1>", "--js-mock", "noequals"])
    assert res.returncode == 1
    assert "--js-mock" in res.stderr

    # --pack-warc without inputs/ndjson
    res = run_cli(["--pack-warc", str(tmp_path / "out.warc")])
    assert res.returncode == 1

    # JS config/debug/trace/state/mock/strict flags
    trace_file = tmp_path / "trace.json"
    state_file = tmp_path / "state.json"
    metrics_file = tmp_path / "metrics.json"
    res = run_cli([
        "-e", 's = Scraper().eval_js("window.customVal", "v");',
        "--html", "<div></div>",
        "--js-mock", "window.customVal=42",
        "--js-mock", "window.rawStr=hello",
        "--js-url", "https://example.com/page",
        "--js-timeout-ms", "1000",
        "--js-memory-mb", "32",
        "--js-shim-config", "{}",
        "--js-trace-file", str(trace_file),
        "--js-state-file", str(state_file),
        "--metrics-file", str(metrics_file),
        "--max-digger-tokens", "5000",
        "--strict-js",
        "--strict-eidos",
    ])
    assert res.returncode == 0, res.stderr
    assert json.loads(res.stdout)["v"] == 42
    assert trace_file.is_file()
    assert state_file.is_file()
    assert metrics_file.is_file()


def test_cli_pack_warc_and_warc_filter_output_modes(tmp_path):
    # Create an NDJSON manifest and pack it into a .warc.gz
    ndjson_file = tmp_path / "pages.ndjson"
    ndjson_file.write_text(
        json.dumps({
            "url": "https://example.com/a",
            "status": 200,
            "headers": {"Content-Type": "text/html"},
            "body": "<h1>Alpha</h1>",
        }) + "\n" +
        json.dumps({
            "url": "https://other.test/b",
            "status": 404,
            "headers": {"Content-Type": "text/html"},
            "body": "<h1>Beta</h1>",
        }) + "\n",
        encoding="utf-8",
    )
    warc_path = tmp_path / "site.warc.gz"
    res_pack = run_cli([
        "--pack-warc", str(warc_path),
        "--pack-ndjson", str(ndjson_file),
        "--pack-base-url", "https://example.com/",
        "--pack-gzip",
    ])
    assert res_pack.returncode == 0, res_pack.stderr
    assert warc_path.is_file()

    # Missing --pack-ndjson file errors explicitly
    res_bad_pack = run_cli([
        "--pack-warc", str(tmp_path / "bad.warc"),
        "--pack-ndjson", str(tmp_path / "missing.ndjson"),
    ])
    assert res_bad_pack.returncode == 1

    # Filter by status, host, content-type, type, url prefix, max-records, and emit --json-array / --json-object / --out-dir
    for fmt_args in (["--json-array"], ["--json-object"], ["--ndjson"]):
        res = run_cli([
            "-s", "h1",
            "--warc", str(warc_path),
            "--warc-type", "response",
            "--warc-status", "200",
            "--warc-content-type", "text/html",
            "--warc-url", "https://example.com/",
            "--warc-host", "example.com",
            "--warc-max-records", "10",
            "--warc-max-record-bytes", "1048576",
            *fmt_args,
        ])
        assert res.returncode == 0, res.stderr
        if fmt_args == ["--json-array"]:
            data = json.loads(res.stdout)
            assert len(data) == 1
            assert data[0]["result"]["matches"]["text"] == "Alpha"
        elif fmt_args == ["--json-object"]:
            data = json.loads(res.stdout)
            assert "https://example.com/a" in data
        else:
            lines = [l for l in res.stdout.splitlines() if l.strip()]
            assert len(lines) == 1

    # --out-dir mode + multi-threaded WARC run
    out_dir = tmp_path / "warc_out"
    res_od = run_cli([
        "-s", "h1",
        "--warc", str(warc_path),
        "--warc-status", "200",
        "--out-dir", str(out_dir),
        "-j", "2",
    ])
    assert res_od.returncode == 0, res_od.stderr
    assert (out_dir / "record_0.json").is_file()

    # Corrupt WARC with --strict-warc returns non-zero
    corrupt_warc = tmp_path / "corrupt.warc"
    corrupt_warc.write_text("NOT_A_WARC_HEADER\r\n\r\n", encoding="utf-8")
    res_strict = run_cli([
        "-s", "h1",
        "--warc", str(corrupt_warc),
        "--strict-warc",
        "--ndjson",
    ])
    assert res_strict.returncode != 0


def test_cli_eidos_fit_batch_and_exports(tmp_path):
    html = """<!DOCTYPE html><html><body><ul>
      <li class="card"><h2 class="title">Alpha</h2><span class="price">$10.00</span></li>
      <li class="card"><h2 class="title">Beta</h2><span class="price">$20.00</span></li>
      <li class="card"><h2 class="title">Gamma</h2><span class="price">$30.00</span></li>
    </ul></body></html>"""
    p1 = tmp_path / "p1.html"
    p2 = tmp_path / "p2.html"
    p1.write_text(html, encoding="utf-8")
    p2.write_text(html, encoding="utf-8")

    model_out = tmp_path / "models" / "catalog.json"
    xsel2_out = tmp_path / "catalog.xsel2.json"
    inspect_out = tmp_path / "inspect.html"

    res = run_cli([
        "--eidos-fit-batch", str(p1), str(p2),
        "--eidos-model-out", str(model_out),
        "--eidos-export-xsel2", str(xsel2_out),
        "--eidos-export-schema", "typescript",
        "--eidos-emit-template", "jinja2",
        "--eidos-inspect", str(inspect_out),
    ])
    assert res.returncode == 0, res.stderr
    assert model_out.is_file()
    assert json.loads(model_out.read_text(encoding="utf-8"))
    assert xsel2_out.is_file()
    assert inspect_out.is_file()
    assert "<" in inspect_out.read_text(encoding="utf-8")
    out = json.loads(res.stdout)
    assert "interface" in out["schema"]
    assert len(out["template"]) > 0





