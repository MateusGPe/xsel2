import gzip
import pytest
import scraperpy


def _make_warc_record(
    warc_type: str,
    target_uri: str,
    content_type: str,
    payload: bytes,
    record_id: str,
) -> bytes:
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


def _sample_warc_bytes() -> bytes:
    r0 = _make_warc_record(
        "warcinfo", "", "application/warc-fields", b"software: xsel2\r\n", "<urn:uuid:0>"
    )
    r1 = _make_warc_record(
        "response",
        "https://example.com/1",
        "application/http; msgtype=response",
        b"HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n\r\n"
        b"<html><h1>First</h1></html>",
        "<urn:uuid:1>",
    )
    r2 = _make_warc_record(
        "response",
        "https://example.com/2",
        "application/http; msgtype=response",
        b"HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n"
        b"<html><h1>Missing</h1></html>",
        "<urn:uuid:2>",
    )
    r3 = _make_warc_record(
        "response",
        "https://other.org/3",
        "application/http; msgtype=response",
        b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
        b"<html><h1>Third</h1></html>",
        "<urn:uuid:3>",
    )
    return r0 + r1 + r2 + r3


def test_warc_reader_streams_file_and_bytes(tmp_path):
    raw = _sample_warc_bytes()
    gz_path = tmp_path / "sample.warc.gz"
    gz_path.write_bytes(gzip.compress(raw))

    with scraperpy.WarcReader(str(gz_path)) as reader:
        recs = list(reader)

    assert len(recs) == 2
    assert recs[0].url == "https://example.com/1"
    assert recs[0].status == 200
    assert recs[0].content_type == "text/html"
    assert recs[0].charset == "utf-8"
    assert "<h1>First</h1>" in recs[0].text
    assert recs[1].url == "https://other.org/3"

    # Also test from_bytes=True
    with scraperpy.WarcReader(raw, from_bytes=True, status_codes="200,404") as reader:
        all_recs = list(reader)
    assert len(all_recs) == 3


def test_scrape_warc_single_and_multi_scraper(tmp_path):
    raw = _sample_warc_bytes()
    warc_path = tmp_path / "sample.warc"
    warc_path.write_bytes(raw)

    s = scraperpy.ScraperPy().select("h1").text().set("h1")
    rows = list(scraperpy.scrape_warc(str(warc_path), s))
    assert len(rows) == 2
    assert rows[0]["url"] == "https://example.com/1"
    assert rows[0]["result"] == {"h1": "First"}
    assert rows[1]["url"] == "https://other.org/3"
    assert rows[1]["result"] == {"h1": "Third"}

    # Multi-scraper dict + include_metadata=False
    scrapers = scraperpy.parse_dsl_string(
        'a = Scraper() | $("h1") | text() -> "title";\n'
    )
    raw_rows = list(
        scraperpy.scrape_warc(
            str(warc_path), scrapers, host="example.com", include_metadata=False
        )
    )
    assert raw_rows == [{"a": {"title": "First"}}]


def test_warc_reader_strict_raises_on_malformed(tmp_path):
    bad = tmp_path / "bad.warc"
    bad.write_bytes(b"BAD_HEADER\r\n\r\n")
    with pytest.raises(RuntimeError):
        with scraperpy.WarcReader(str(bad), strict=True) as reader:
            list(reader)


def test_warc_writer_roundtrip_and_wacz(tmp_path):
    import json
    import zipfile

    out_gz = tmp_path / "packed.warc.gz"
    with scraperpy.WarcWriter(str(out_gz)) as w:
        w.write_resource(
            "https://example.com/page.html",
            "text/html; charset=utf-8",
            b"<html><body><h1>Resource</h1></body></html>",
        )
        w.write_response(
            "https://example.com/api",
            200,
            "OK",
            {"Content-Type": "text/html; charset=utf-8"},
            b"<html><body><h1>Response</h1></body></html>",
        )

    with scraperpy.WarcReader(str(out_gz), warc_types="all", status_codes="all", content_types="all") as r:
        recs = list(r)
        assert [rec.warc_type for rec in recs] == ["warcinfo", "resource", "response"]
        assert recs[1].url == "https://example.com/page.html"
        assert recs[2].status == 200
        assert r.wacz_metadata is None

    wacz_path = tmp_path / "bundle.wacz"
    dp = json.dumps({"title": "PyWACZ", "desc": "From pytest"})
    with zipfile.ZipFile(wacz_path, "w") as zf:
        zf.writestr("datapackage.json", dp)
        zf.write(out_gz, "archive/01.warc.gz")

    with scraperpy.WarcReader(str(wacz_path)) as r:
        meta = r.wacz_metadata
        assert meta is not None
        assert meta["title"] == "PyWACZ"
        assert meta["archive_entries"] == ["archive/01.warc.gz"]
        recs = list(r)
        assert len(recs) == 2

    s = scraperpy.ScraperPy().select("h1").text().set("h1")
    rows = list(scraperpy.scrape_warc(str(wacz_path), s))
    assert [row["result"] for row in rows] == [{"h1": "Resource"}, {"h1": "Response"}]


def test_warc_python_input_validation(tmp_path):
    import pytest

    with pytest.raises(TypeError):
        scraperpy.WarcReader(None)
    with pytest.raises(TypeError):
        scraperpy.WarcReader(123)

    out_warc = tmp_path / "val.warc"
    with scraperpy.WarcWriter(str(out_warc), write_warcinfo=False) as w:
        with pytest.raises(TypeError):
            w.write_response("https://a.test/", 200, "OK", {"X-Num": 123}, b"hi")

