"""Structured extraction: dl, forms, extract_links, extract_media, readability, microdata."""

import scraperpy as sp
from _helpers import load_topic

html, scrapers = load_topic(
    "structured_extraction",
    [
        "extraction_dl_and_forms",
        "extraction_links_and_media",
        "extraction_readability_and_microdata",
    ],
)

# 1. Verify DSL snippets
d_df = scrapers["dl_and_forms"].from_string(html)
assert d_df["specs"]["switch_type"] == "Tactile Brown"
assert d_df["specs"]["connectivity"] == ["USB-C", "Bluetooth 5.3"]
assert d_df["forms"][0]["action"] == "https://shop.example.com/api/notify"
assert len(d_df["forms"][0]["fields"]) == 5

d_lm = scrapers["links_and_media"].from_string(html)
assert d_lm["links_info"]["pagination"]["next"] == "https://shop.example.com/catalog?page=2"
assert d_lm["media"][0]["srcset"][-1]["url"] == "https://cdn.example.com/img/kb-800.webp"

d_rm = scrapers["readability_and_microdata"].from_string(html)
assert "Mechanical Keyboard Pro" in d_rm["article"]["title"]
assert d_rm["article"]["word_count"] > 20
assert d_rm["microdata"][0]["name"] == "Mechanical Keyboard Pro"
assert d_rm["microdata"][0]["brand"] == "KeyCraft"
assert d_rm["microdata"][0]["url"] == "https://shop.example.com/catalog/kb-pro"

# 2. Verify fluent ScraperPy parity + InsertOptions
opts = sp.InsertOptions()
opts.mode = sp.InsertMode.Overwrite

py_res = (
    sp.ScraperPy()
    .select("dl.specs")
    .dl(key="specs", normalize_keys=True, opts=opts)
    .select("html")
    .forms(key="forms", base_url="https://shop.example.com", opts=opts)
    .extract_links(key="links", base_url="https://shop.example.com", opts=opts)
    .extract_media(key="media", base_url="https://cdn.example.com", opts=opts)
    .readability(key="article", include_headings=True, opts=opts)
    .microdata(key="microdata", resolve_urls=True, base_url="https://shop.example.com", opts=opts)
    .from_string(html)
)
assert py_res["specs"]["switch_type"] == "Tactile Brown"
assert py_res["forms"][0]["method"] == "POST"
assert py_res["links"]["pagination"]["canonical"] == "https://shop.example.com/catalog/kb-pro"
assert len(py_res["media"]) >= 2
assert len(py_res["article"]["headings"]) >= 1
assert py_res["microdata"][0]["brand"] == "KeyCraft"

print("structured_extraction: OK")
