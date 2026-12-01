#!/usr/bin/env python3
"""Generate src/common/phone_metadata.hpp from Google's PhoneNumberMetadata.xml."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import urllib.request
import xml.etree.ElementTree as ET

DEFAULT_METADATA_URL = (
    "https://raw.githubusercontent.com/google/libphonenumber/master/"
    "resources/PhoneNumberMetadata.xml"
)

_WHITESPACE_RE = re.compile(r"\s+")
_DOLLAR_GROUP_RE = re.compile(r"\$(\d+)")


@dataclass(frozen=True)
class CountryEntry:
    region: str
    calling_code: int
    is_main_country: bool
    national_prefix: str
    length_bitmask: int
    leading_digits: str
    general_pattern: str
    format_pattern: str
    format_rule: str
    intl_format_rule: str


def _parse_possible_lengths(spec: str) -> int:
    """Convert PhoneNumberMetadata possibleLengths attribute (e.g. '[5-8],10') to a bitmask."""
    mask = 0
    for part in spec.replace("[", "").replace("]", "").split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            lo_s, hi_s = part.split("-", 1)
            lo, hi = int(lo_s), int(hi_s)
            for n in range(lo, hi + 1):
                if 0 <= n < 32:
                    mask |= 1 << n
        else:
            n = int(part)
            if 0 <= n < 32:
                mask |= 1 << n
    return mask


def _clean_regex(text: str | None) -> str:
    return _WHITESPACE_RE.sub("", text or "")


def _to_re2_rewrite(rule: str | None) -> str:
    if not rule or rule.strip() == "NA":
        return ""
    return _DOLLAR_GROUP_RE.sub(r"\\\1", rule.strip())


def _cpp_escape(s: str) -> str:
    out: list[str] = ['"']
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def parse_metadata_xml(
    xml_text: str, regions: set[str] | None = None
) -> list[CountryEntry]:
    """Parse PhoneNumberMetadata.xml into sorted CountryEntry records."""
    root = ET.fromstring(xml_text)
    entries: list[CountryEntry] = []

    for terr in root.findall("./territories/territory"):
        region = (terr.attrib.get("id") or "").strip().upper()
        # Skip non-ISO global codes like "001" unless explicitly requested.
        if len(region) != 2 or not region.isalpha():
            continue
        if regions is not None and region not in regions:
            continue

        cc_str = terr.attrib.get("countryCode", "")
        if not cc_str.isdigit():
            continue
        calling_code = int(cc_str)
        is_main = terr.attrib.get("mainCountryForCode", "false").lower() == "true"
        national_prefix = terr.attrib.get("nationalPrefix", "").strip()
        leading_digits = _clean_regex(terr.attrib.get("leadingDigits"))

        general_pat = _clean_regex(
            terr.findtext("./generalDesc/nationalNumberPattern")
        )
        if not general_pat:
            continue

        length_mask = 0
        for pl in terr.findall(".//possibleLengths"):
            nat = pl.attrib.get("national", "")
            if nat:
                length_mask |= _parse_possible_lengths(nat)
        if length_mask == 0:
            # Fallback: allow common lengths 4..15 if XML omitted possibleLengths.
            for n in range(4, 16):
                length_mask |= 1 << n

        fmt_pattern = ""
        fmt_rule = ""
        intl_rule = ""
        for nf in terr.findall("./availableFormats/numberFormat"):
            pat = _clean_regex(nf.attrib.get("pattern"))
            rule = nf.findtext("./format")
            if not (pat and rule):
                continue
            intl_raw = nf.findtext("./intlFormat")
            has_intl = intl_raw is not None and intl_raw.strip() != "NA"
            # Prefer a format with intlFormat (skipping local-only 7-digit formats like US)
            if not fmt_pattern or has_intl:
                fmt_pattern = pat
                fmt_rule = rule.strip()
                intl_rule = intl_raw.strip() if has_intl else ""
                if has_intl:
                    break

        entries.append(
            CountryEntry(
                region=region,
                calling_code=calling_code,
                is_main_country=is_main,
                national_prefix=national_prefix,
                length_bitmask=length_mask,
                leading_digits=leading_digits,
                general_pattern=general_pat,
                format_pattern=fmt_pattern,
                format_rule=fmt_rule,
                intl_format_rule=intl_rule,
            )
        )

    entries.sort(key=lambda e: e.region)
    return entries


def render_header(entries: list[CountryEntry]) -> str:
    """Render self-contained C++20 constexpr phone_metadata.hpp."""
    cc_index = sorted(
        enumerate(entries),
        key=lambda item: (item[1].calling_code, not item[1].is_main_country, item[1].region),
    )

    lines: list[str] = [
        "// Auto-generated by scripts/generate_phone_db.py. Do not edit manually.",
        "#pragma once",
        "",
        "#include <algorithm>",
        "#include <array>",
        "#include <cstdint>",
        "#include <span>",
        "#include <string_view>",
        "",
        "namespace xsel::phone::detail {",
        "",
        "struct CountryMetadata {",
        "  std::string_view region;",
        "  uint16_t calling_code;",
        "  bool is_main_country;",
        "  std::string_view national_prefix;",
        "  uint32_t length_bitmask;",
        "  std::string_view leading_digits;",
        "  std::string_view general_pattern;",
        "  std::string_view format_pattern;",
        "  std::string_view format_rule;",
        "  std::string_view intl_format_rule;",
        "};",
        "",
        "struct CallingCodeIndex {",
        "  uint16_t calling_code;",
        "  uint16_t country_index;",
        "};",
        "",
        f"inline constexpr std::array<CountryMetadata, {len(entries)}> kCountriesByRegion = {{{{",
    ]

    for e in entries:
        lines.append(
            "  {"
            f"{_cpp_escape(e.region)}, "
            f"{e.calling_code}, "
            f"{'true' if e.is_main_country else 'false'}, "
            f"{_cpp_escape(e.national_prefix)}, "
            f"0x{e.length_bitmask:08x}u, "
            f"{_cpp_escape(e.leading_digits)}, "
            f"{_cpp_escape(e.general_pattern)}, "
            f"{_cpp_escape(e.format_pattern)}, "
            f"{_cpp_escape(_to_re2_rewrite(e.format_rule))}, "
            f"{_cpp_escape(_to_re2_rewrite(e.intl_format_rule))}"
            "},"
        )

    lines.extend(
        [
            "}};",
            "",
            f"inline constexpr std::array<CallingCodeIndex, {len(cc_index)}> kCallingCodes = {{{{",
        ]
    )

    for idx, e in cc_index:
        lines.append(f"  {{{e.calling_code}, {idx}}},")

    lines.extend(
        [
            "}};",
            "",
            "[[nodiscard]] inline constexpr const CountryMetadata* find_country_by_region(",
            "    std::string_view region) noexcept {",
            "  auto it = std::lower_bound(",
            "      kCountriesByRegion.begin(), kCountriesByRegion.end(), region,",
            "      [](const CountryMetadata& c, std::string_view r) { return c.region < r; });",
            "  if (it != kCountriesByRegion.end() && it->region == region) {",
            "    return &(*it);",
            "  }",
            "  return nullptr;",
            "}",
            "",
            "[[nodiscard]] inline constexpr std::span<const CallingCodeIndex>",
            "find_countries_by_calling_code(uint16_t calling_code) noexcept {",
            "  auto lo = std::lower_bound(",
            "      kCallingCodes.begin(), kCallingCodes.end(), calling_code,",
            "      [](const CallingCodeIndex& idx, uint16_t cc) { return idx.calling_code < cc; });",
            "  auto hi = std::upper_bound(",
            "      lo, kCallingCodes.end(), calling_code,",
            "      [](uint16_t cc, const CallingCodeIndex& idx) { return cc < idx.calling_code; });",
            "  return {lo, static_cast<std::size_t>(hi - lo)};",
            "}",
            "",
            "}  // namespace xsel::phone::detail",
            "",
        ]
    )
    return "\n".join(lines)


def _load_xml(source: str) -> str:
    path = Path(source)
    if path.exists():
        return path.read_text(encoding="utf-8")
    with urllib.request.urlopen(source, timeout=30) as resp:  # noqa: S310
        return resp.read().decode("utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--xml",
        default=DEFAULT_METADATA_URL,
        help="Path or URL to Google PhoneNumberMetadata.xml",
    )
    parser.add_argument(
        "--regions",
        default="",
        help="Optional comma-separated ISO alpha-2 region filter (default: all)",
    )
    parser.add_argument(
        "--out",
        default="src/common/phone_metadata.hpp",
        help="Output C++ header path",
    )
    args = parser.parse_args()

    region_filter = (
        {r.strip().upper() for r in args.regions.split(",") if r.strip()}
        if args.regions
        else None
    )
    xml_text = _load_xml(args.xml)
    entries = parse_metadata_xml(xml_text, regions=region_filter)
    header = render_header(entries)

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(header, encoding="utf-8")
    print(f"Generated {out_path} with {len(entries)} regions ({len(header)} bytes).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
