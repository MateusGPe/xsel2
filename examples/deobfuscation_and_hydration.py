"""Deobfuscation, visible_text, AES-128-CBC, and Nuxt/RSC/M3U8 hydration parsing."""

import base64
import scraperpy as sp
from _helpers import load_topic

html, scrapers = load_topic(
    "deobfuscation_and_hydration",
    ["deobfuscation_text_and_aes", "hydration_devalue_rsc_m3u8"],
)

# 1. Verify DSL snippets
d_deob = scrapers["deobfuscation_demo"].from_string(html)
assert d_deob["email"] == "info@example.com"
assert d_deob["rot_decoded"] == "hello world"
assert d_deob["rev_decoded"] == "hello world"
assert "Keyboard" in d_deob["visible"]
assert "HIDDEN_NOISE" not in d_deob["visible"]
assert base64.b64decode(d_deob["aes_b64"]) == bytes.fromhex("6bc1bee22e409f96e93d7e117393172a")

d_hyd = scrapers["hydration_demo"].from_string(html)
assert d_hyd["nuxt"]["title"] == "Mechanical Pro"
assert d_hyd["nuxt"]["inStock"] is True
assert d_hyd["rsc"]["ready"] is True
assert d_hyd["rsc"]["count"] == 3
assert d_hyd["hls"]["segments"][0]["uri"] == "segment_0.ts"

# 2. Verify fluent ScraperPy parity
py_res = (
    sp.ScraperPy()
    .select("a.__cf_email__").attr("data-cfemail").decode_cf_email().set("email")
    .select("span.rot13-msg").text().rot13().set("rot")
    .select("span.rev-msg").text().reverse_text().set("rev")
    .select("div.vis-msg").visible_text().squish().set("visible")
    .select("span.aes-hex").text().decrypt_aes128(
        "2b7e151628aed2a6abf7158809cf4f3c",
        "000102030405060708090a0b0c0d0e0f",
        encoding="hex",
        unpad=False,
    ).base64_encode().set("aes_b64")
    .select("script#__NUXT_DATA__").text().parse_devalue("nuxt")
    .select("script.rsc-stream").text().parse_rsc("rsc")
    .select("pre.hls-playlist").text().parse_m3u8("hls")
    .from_string(html)
)
assert py_res["email"] == "info@example.com"
assert py_res["rot"] == "hello world"
assert py_res["rev"] == "hello world"
assert "HIDDEN_NOISE" not in py_res["visible"]
assert py_res["nuxt"]["title"] == "Mechanical Pro"
assert py_res["rsc"]["ready"] is True
assert py_res["hls"]["segments"][0]["uri"] == "segment_0.ts"

print("deobfuscation_and_hydration: OK")
