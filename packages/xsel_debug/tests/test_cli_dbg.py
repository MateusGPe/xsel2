import json
import os
import subprocess
from pathlib import Path


def _xsel_dbg_bin() -> str:
    return os.environ["XSEL_DBG_BIN"]


def test_cli_dbg_step_trace_and_file(tmp_path: Path):
    trace_file = tmp_path / "trace.json"
    dsl = 'p = Scraper() | $("h1") { text | trim | lower -> "title" }'
    html = "<h1>  Hello World  </h1>"

    proc = subprocess.run(
        [
            _xsel_dbg_bin(),
            "-e",
            dsl,
            "--html",
            html,
            "--step-trace",
            "--step-trace-file",
            str(trace_file),
            "-c",
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    out = json.loads(proc.stdout)
    assert out["title"] == "hello world"
    assert "ScraperRun" in proc.stderr
    assert trace_file.exists()

    rep = json.loads(trace_file.read_text(encoding="utf-8"))
    assert rep["total_steps"] > 0
    assert rep["total_errors"] == 0
    assert "root" in rep


def test_cli_dbg_interactive_stepper():
    dsl = 'p = Scraper() | $("p") { text | trim | lower -> "v" }'
    html = "<p>  HI  </p>"
    scripted_input = "p values\nbt\nn\ns\nc\n"

    proc = subprocess.run(
        [
            _xsel_dbg_bin(),
            "-e",
            dsl,
            "--html",
            html,
            "--step-debug",
            "-c",
        ],
        input=scripted_input,
        capture_output=True,
        text=True,
        check=True,
    )
    out = json.loads(proc.stdout)
    assert out["v"] == "hi"
    assert "dbg>" in proc.stderr
    assert "ScraperRun" in proc.stderr


def test_cli_dbg_abort_from_stepper():
    dsl = 'p = Scraper() | $("p") { text | trim | lower -> "v" }'
    html = "<p>  HI  </p>"

    proc = subprocess.run(
        [
            _xsel_dbg_bin(),
            "-e",
            dsl,
            "--html",
            html,
            "--step-debug",
            "-c",
        ],
        input="q\n",
        capture_output=True,
        text=True,
        check=True,
    )
    out = json.loads(proc.stdout)
    assert "v" not in out


def test_cli_dbg_hardening_rejects_conflicting_and_missing_inputs():
    # Conflicting -d and -e
    p1 = subprocess.run(
        [_xsel_dbg_bin(), "-d", "a.dsl", "-e", 's = Scraper() | $("p") { text -> "v" }', "--html", "<p>x</p>"],
        capture_output=True,
        text=True,
    )
    assert p1.returncode != 0

    # Nonexistent -f HTML file
    p2 = subprocess.run(
        [_xsel_dbg_bin(), "-e", 's = Scraper() | $("p") { text -> "v" }', "-f", "/nonexistent_file_12345.html"],
        capture_output=True,
        text=True,
    )
    assert p2.returncode != 0

    # Ambiguous multi-scraper DSL without -n
    p3 = subprocess.run(
        [_xsel_dbg_bin(), "-e", 'a = Scraper() | $("p") { text -> "x" }; b = Scraper() | $("p") { text -> "y" };', "--html", "<p>x</p>"],
        capture_output=True,
        text=True,
    )
    assert p3.returncode != 0
