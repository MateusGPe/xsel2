"""Open metadata standards: RDFa, Microformats2, COinS, spec formats & format_metadata."""

import scraperpy as sp
from _helpers import load_topic

html, scrapers = load_topic(
    "open_metadata_standards",
    ["metadata_rdfa_mf2_coins", "metadata_spec_and_profiles"],
)

# 1. Verify DSL snippets
d_rmc = scrapers["rdfa_mf2_coins"].from_string(html)
assert d_rmc["rdfa"][0]["name"] == "Ada Lovelace"
assert d_rmc["rdfa"][0]["url"] == "https://example.com/people/ada"
assert d_rmc["mf2"]["items"][0]["properties"]["name"] == ["IndieWeb Note"]
assert d_rmc["coins"][0]["title"] == "Analytical Engine Notes"

d_spec = scrapers["spec_and_profiles"].from_string(html)
assert d_spec["meta"]["open_graph"]["images"][0]["url"] == "https://example.com/assets/og-cover.png"
assert d_spec["microdata"]["items"][0]["properties"]["name"] == ["Grace Hopper"]
assert d_spec["links"]["discovery"]["feeds"][0]["href"] == "https://example.com/feed.xml"
assert d_spec["links"]["discovery"]["webmention"] == "https://example.com/webmention"
assert d_spec["citation"]["doi"] == "10.1000/engine-1843"

# 2. Verify fluent ScraperPy parity + InsertOptions
opts = sp.InsertOptions()
opts.mode = sp.InsertMode.Overwrite

py_res = (
    sp.ScraperPy()
    .select("html")
    .extract_meta(key="meta", format="spec", resolve_urls=True, base_url="https://example.com", opts=opts)
    .microdata(key="microdata", resolve_urls=True, base_url="https://example.com", format="spec", opts=opts)
    .extract_links(key="links", base_url="https://example.com", format="spec", opts=opts)
    .rdfa(key="rdfa", resolve_urls=True, base_url="https://example.com", format="common", opts=opts)
    .microformats(key="mf2", base_url="https://example.com", format="common", opts=opts)
    .coins(key="coins", format="common", opts=opts)
    .format_metadata(profile="citation", source_key="meta", target_key="citation")
    .from_string(html)
)
assert py_res["rdfa"][0]["name"] == "Ada Lovelace"
assert py_res["mf2"]["items"][0]["name"] == "IndieWeb Note"
assert py_res["coins"][0]["title"] == "Analytical Engine Notes"
assert py_res["citation"]["title"] == "Analytical Engine Notes"

print("open_metadata_standards: OK")
