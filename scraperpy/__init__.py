try:
    from _scraperpy import (
        AhoCorasick,
        DOM_BACKEND,
        Document,
        ErrorPolicy,
        HAS_QUICKJS,
        InsertMode,
        InsertOptions,
        ScraperPy,
        Value,
        WarcReader,
        WarcRecord,
        WarcWriter,
        __version__,
        jmespath_eval,
        json_parse,
        json_schema_validate,
        jsonpath_query,
        load_scrapers,
        parse_dsl_string,
        parse_js,
        scrape_many,
        scrape_warc,
    )
except ModuleNotFoundError:
    from ._scraperpy import (
        AhoCorasick,
        DOM_BACKEND,
        Document,
        ErrorPolicy,
        HAS_QUICKJS,
        InsertMode,
        InsertOptions,
        ScraperPy,
        Value,
        WarcReader,
        WarcRecord,
        WarcWriter,
        __version__,
        jmespath_eval,
        json_parse,
        json_schema_validate,
        jsonpath_query,
        load_scrapers,
        parse_dsl_string,
        parse_js,
        scrape_many,
        scrape_warc,
    )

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
    "HAS_QUICKJS",
    "InsertMode",
    "InsertOptions",
    "ScraperPy",
    "Value",
    "WarcReader",
    "WarcRecord",
    "WarcWriter",
    "__version__",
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
