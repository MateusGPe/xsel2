import ast
from pathlib import Path

import scraperpy

try:
    import _scraperpy as _sp
except ModuleNotFoundError:
    from scraperpy import _scraperpy as _sp

REPO_ROOT = Path(__file__).resolve().parents[2]
STUBS_DIR = REPO_ROOT / "scraperpy-stubs"


def test_stub_no_duplicate_classes_and_init_stub_exists():
    init_stub = STUBS_DIR / "__init__.pyi"
    assert init_stub.is_file(), "scraperpy-stubs/__init__.pyi is missing"

    core_stub = STUBS_DIR / "_scraperpy.pyi"
    tree = ast.parse(core_stub.read_text(encoding="utf-8"))
    class_names = [n.name for n in tree.body if isinstance(n, ast.ClassDef)]
    assert len(class_names) == len(set(class_names)), (
        f"Duplicate class definitions in _scraperpy.pyi: {class_names}"
    )

    classes = {n.name: n for n in tree.body if isinstance(n, ast.ClassDef)}
    warc_iter_methods = {
        m.name
        for m in classes["_WarcScrapeIter"].body
        if isinstance(m, (ast.FunctionDef, ast.AsyncFunctionDef))
    }
    assert "wacz_metadata" not in warc_iter_methods

    scraper_members = {
        m.name
        for m in classes["ScraperPy"].body
        if isinstance(m, (ast.FunctionDef, ast.AsyncFunctionDef))
    }
    for required in (
        "strict_js",
        "max_scan_bytes",
        "max_digger_tokens",
        "set_js_shim_config",
        "set_js_debug",
        "js_mock_value",
        "js_mock_fn",
        "js_mock_fetch",
        "add_js_spy",
        "js_spy",
        "js_debug_report",
        "js_needed_mocks",
        "js_shim_state",
        "js_mock",
        "js_debug",
    ):
        assert required in scraper_members, f"Missing {required} in _scraperpy.pyi ScraperPy"
        assert hasattr(_sp.ScraperPy, required), f"Missing {required} on runtime _scraperpy.ScraperPy"
