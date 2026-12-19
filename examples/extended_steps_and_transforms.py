"""Extended DOM, parsing, URL, crypto, regex, and JSON/dict step examples."""

import tempfile
from pathlib import Path
import scraperpy as sp
from _helpers import load_topic

html, scrapers = load_topic(
    "extended_steps_and_transforms",
    ["extended_steps_and_transforms"],
)

# 1. Verify DSL scraper output
dsl_out = scrapers["extended_steps_and_transforms"].from_string(html)
assert dsl_out["sku"] == "SKU-42", dsl_out
assert dsl_out["parent_class"] == "item-link", dsl_out
assert dsl_out["intro_notes"] == ["Alpha & Beta", "Fast delivery"], dsl_out
assert dsl_out["url"] == "https://shop.example.com/item?a=1&b=2&page=2&lang=en", dsl_out
assert dsl_out["encoded_q"] == "hello+world", dsl_out
assert dsl_out["decoded_q"] == "hello world", dsl_out
assert dsl_out["price"]["currency"] == "BRL", dsl_out
assert abs(dsl_out["price"]["amount"] - 1250.75) < 1e-6, dsl_out
assert abs(dsl_out["size_mib"] - 2048.0) < 1e-6, dsl_out
assert abs(dsl_out["si_val"] - 0.45) < 1e-9, dsl_out
assert dsl_out["dt_fmt"] == "2025/05/01", dsl_out
assert dsl_out["short_bio"] == "Portable wor...", dsl_out
assert dsl_out["clean_ctrl"] == "hithere", dsl_out
assert dsl_out["hex_out"] == "68656c6c6f", dsl_out
assert dsl_out["hex_decoded"] == "hi", dsl_out
assert len(dsl_out["hmac"]) == 64, dsl_out
assert dsl_out["tags"] == ["c++", "cmake", "re2"], dsl_out
assert dsl_out["tag_count"] == 3, dsl_out
assert dsl_out["filtered"] == ["NVMe SSD 16GB", "NVMe SSD 16GB Refurbished"], dsl_out
assert dsl_out["user_name"] == "Ada", dsl_out
assert dsl_out["user"]["name"] == "Ada Lovelace", dsl_out
assert dsl_out["patched"] is True, dsl_out
assert len(dsl_out["grouped"]["a"]) == 2, dsl_out
assert len(dsl_out["toc"]) == 2, dsl_out
assert dsl_out["specs_lists"][0][0] == "NVMe SSD 16GB", dsl_out

# 2. Verify fluent ScraperPy parity for all 26 new steps + parse_number(si=True)
py_out = (
    sp.ScraperPy()
    .select("main.catalog")
    .headings(key="toc", min_level=1, max_level=2)
    .lists(key="specs_lists", nested=True)
    .select("span.badge")
    .closest(".product-card", attr="data-sku")
    .set("sku")
    .select("span.badge")
    .parent(attr="class")
    .set("parent_class")
    .select("h2")
    .siblings("p", direction="next")
    .squish()
    .set("intro_notes")
    .select("a.item-link")
    .attr("href")
    .normalize_url()
    .set_query_param("page", "2")
    .merge_query_params({"lang": "en"})
    .set("url")
    .select(".query")
    .text()
    .url_encode(space_as_plus=True)
    .set("encoded_q")
    .select(".decoded")
    .text()
    .url_decode()
    .set("decoded_q")
    .select(".price")
    .text()
    .parse_price(key="price", default_currency="USD")
    .select(".size")
    .text()
    .parse_bytes(unit="mib", key="size_mib")
    .select(".views")
    .text()
    .parse_number(key="si_val", si=True)
    .select(".dt")
    .text()
    .format_date("%Y/%m/%d", key="dt_fmt")
    .select(".bio")
    .text()
    .truncate(12, "...")
    .set("short_bio")
    .select(".ctrl")
    .text()
    .strip_control_chars(keep_newlines=False)
    .set("clean_ctrl")
    .select(".hex-in")
    .text()
    .hex_encode()
    .set("hex_out")
    .select(".hex-raw")
    .text()
    .hex_decode()
    .set("hex_decoded")
    .select(".hex-in")
    .text()
    .hmac_sha256("secret")
    .set("hmac")
    .select(".tags")
    .text()
    .regex_split("[,;]+")
    .trim()
    .set("tags")
    .select(".tags")
    .text()
    .regex_count("[a-z0-9+]+")
    .to_int(key="tag_count")
    .select("ul.specs")
    .find_all("li", sp.Value.Text)
    .filter_all(["NVMe", "SSD", "16GB"])
    .set("filtered")
    .select("pre.flat-data")
    .text()
    .json_parse()
    .unflatten_keys(".")
    .group_by("items", "cat", "grouped")
    .json_pointer("/user/name", key="user_name")
    .json_merge_patch('{"patched": true}')
    .json_patch('[{"op":"replace","path":"/user/name","value":"Ada Lovelace"}]')
    .from_string(html)
)

assert py_out["sku"] == "SKU-42", py_out
assert py_out["user"]["name"] == "Ada Lovelace", py_out
assert py_out["patched"] is True, py_out
assert len(py_out["grouped"]["a"]) == 2, py_out

# 3. Verify WARC writing, reading, record metadata, and scrape_warc
with tempfile.TemporaryDirectory() as tmp_dir:
    warc_path = str(Path(tmp_dir) / "sample.warc.gz")
    writer = sp.WarcWriter(warc_path, gzip=True)
    writer.write_resource(
        url="https://example.test/data.txt",
        content_type="text/plain; charset=utf-8",
        payload=b"hello warc",
    )
    writer.write_response(
        url="https://example.test/page.html",
        status=200,
        reason="OK",
        headers={"Content-Type": "text/html; charset=utf-8"},
        body=b"<html><body><h1>WARC Title</h1></body></html>",
    )
    writer.flush()
    writer.close()

    reader = sp.WarcReader(warc_path, warc_types="response,resource", content_types="")
    assert reader.wacz_metadata is None
    records = list(reader)
    reader.close()
    assert len(records) == 2, len(records)

    res_rec, resp_rec = records
    assert res_rec.warc_version == "WARC/1.1"
    assert res_rec.warc_type == "resource"
    assert res_rec.record_id
    assert res_rec.warc_content_type == "text/plain; charset=utf-8"
    assert res_rec.content_length > 0

    assert resp_rec.warc_type == "response"
    assert resp_rec.content_type == "text/html"
    assert resp_rec.charset.lower() == "utf-8"
    assert isinstance(resp_rec.warc_headers, dict)
    assert isinstance(resp_rec.http_headers, dict)

    warc_scraper = sp.ScraperPy().select("h1").text().set("heading")
    scrape_iter = sp.scrape_warc(warc_path, warc_scraper)
    scraped = list(scrape_iter)
    scrape_iter.close()
    assert len(scraped) == 1, scraped
    assert scraped[0]["result"]["heading"] == "WARC Title", scraped[0]

# --- Eidos structural induction, distillation, and extraction ---
if sp.HAS_EIDOS:
    catalog_html = (
        "<html><body><ul class='products'>"
        "<li class='card'><h2>Alpha</h2><span class='price'>$10.00</span></li>"
        "<li class='card'><h2>Beta</h2><span class='price'>$20.00</span></li>"
        "<li class='card'><h2>Gamma</h2><span class='price'>$30.00</span></li>"
        "</ul></body></html>"
    )
    eidos_scraper = (
        sp.ScraperPy()
        .set_strict_eidos(False)
        .eidos_fit(
            key="eidos_items",
            mode="list",
            normalize=True,
            context={"locale": "en-US"},
            save_model_key="eidos_rules",
            diag_key="eidos_diag",
            diag={"min_records": 1},
        )
        .eidos_distill(key="eidos_distilled", format="html", top_k=2)
    )
    eidos_out = eidos_scraper.from_string(catalog_html)
    assert len(eidos_out["eidos_items"]) == 3, eidos_out
    assert isinstance(eidos_out["eidos_rules"], dict), eidos_out
    assert eidos_out["eidos_diag"]["healthy"] is True, eidos_out
    assert isinstance(eidos_out["eidos_distilled"], str) and eidos_out["eidos_distilled"]
    assert eidos_scraper.metrics()["eidos_fit_attempts"] == 1
    assert eidos_scraper.metrics()["eidos_distill_attempts"] == 1

    eidos_ext = sp.ScraperPy().eidos_extract(model=eidos_out["eidos_rules"], key="eidos_extracted")
    eidos_ext_out = eidos_ext.from_string(catalog_html)
    assert len(eidos_ext_out["eidos_extracted"]) == 3, eidos_ext_out
    assert eidos_ext.metrics()["eidos_extract_attempts"] == 1

print("extended_steps_and_transforms: all assertions passed")
