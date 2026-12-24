try:
    import _scraperpy as _core
except ModuleNotFoundError:
    from . import _scraperpy as _core  # type: ignore[no-redef]

AhoCorasick = _core.AhoCorasick
DOM_BACKEND = _core.DOM_BACKEND
Document = _core.Document
ErrorPolicy = _core.ErrorPolicy
HAS_QUICKJS = _core.HAS_QUICKJS
HAS_EIDOS = _core.HAS_EIDOS
if HAS_EIDOS:
    eidos_emit_template = _core.eidos_emit_template
    eidos_export_schema = _core.eidos_export_schema
    eidos_export_xsel2_spec = _core.eidos_export_xsel2_spec
    eidos_fit_documents = _core.eidos_fit_documents
    eidos_inspect = _core.eidos_inspect
else:
    eidos_emit_template = None  # type: ignore[assignment,misc]
    eidos_export_schema = None  # type: ignore[assignment,misc]
    eidos_export_xsel2_spec = None  # type: ignore[assignment,misc]
    eidos_fit_documents = None  # type: ignore[assignment,misc]
    eidos_inspect = None  # type: ignore[assignment,misc]
InsertMode = _core.InsertMode
InsertOptions = _core.InsertOptions
ScraperPy = _core.ScraperPy
Value = _core.Value
__version__ = _core.__version__
jmespath_eval = _core.jmespath_eval
json_parse = _core.json_parse
json_schema_validate = _core.json_schema_validate
jsonpath_query = _core.jsonpath_query
load_scrapers = _core.load_scrapers
parse_dsl_string = _core.parse_dsl_string
parse_js = _core.parse_js
scrape_many = _core.scrape_many

HAS_WARC: bool = hasattr(_core, "WarcReader")
if HAS_WARC:
    WarcReader = _core.WarcReader
    WarcRecord = _core.WarcRecord
    WarcWriter = _core.WarcWriter
    scrape_warc = _core.scrape_warc
else:
    WarcReader = None  # type: ignore[assignment,misc]
    WarcRecord = None  # type: ignore[assignment,misc]
    WarcWriter = None  # type: ignore[assignment,misc]
    scrape_warc = None  # type: ignore[assignment,misc]

try:
    from _scraperpy_debug import DebugSession
except ModuleNotFoundError:
    try:
        from ._scraperpy_debug import DebugSession
    except ImportError:
        DebugSession = None  # type: ignore[assignment,misc]

HAS_DEBUG_TRACE: bool = DebugSession is not None

__all__ = [
    "AhoCorasick",
    "DOM_BACKEND",
    "DebugSession",
    "Document",
    "ErrorPolicy",
    "HAS_DEBUG_TRACE",
    "HAS_EIDOS",
    "HAS_QUICKJS",
    "InsertMode",
    "InsertOptions",
    "ScraperPy",
    "Value",
    "WarcReader",
    "WarcRecord",
    "WarcWriter",
    "__version__",
    "eidos_emit_template",
    "eidos_export_schema",
    "eidos_export_xsel2_spec",
    "eidos_fit_documents",
    "eidos_inspect",
    "jmespath_eval",
    "json_parse",
    "json_schema_validate",
    "jsonpath_query",
    "load_scrapers",
    "parse_dsl_string",
    "parse_js",
    "scrape_many",
    "scrape_warc",
]
