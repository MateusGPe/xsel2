import sys
import textwrap
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))

from generate_phone_db import parse_metadata_xml, render_header


FIXTURE_XML = textwrap.dedent("""\
    <phoneNumberMetadata>
      <territories>
        <territory id="US" countryCode="1" mainCountryForCode="true"
                   nationalPrefix="1" leadingDigits="[2-9]">
          <generalDesc>
            <nationalNumberPattern>[2-9]\\d{9}</nationalNumberPattern>
          </generalDesc>
          <fixedLine>
            <possibleLengths national="10"/>
          </fixedLine>
          <availableFormats>
            <numberFormat pattern="(\\d{3})(\\d{4})">
              <format>$1-$2</format>
              <intlFormat>NA</intlFormat>
            </numberFormat>
            <numberFormat pattern="(\\d{3})(\\d{3})(\\d{4})">
              <leadingDigits>[2-9]</leadingDigits>
              <format>($1) $2-$3</format>
              <intlFormat>$1-$2-$3</intlFormat>
            </numberFormat>
          </availableFormats>
        </territory>
        <territory id="BR" countryCode="55" mainCountryForCode="true"
                   nationalPrefix="0">
          <generalDesc>
            <nationalNumberPattern>
              (?:[14689][1-9]|2[12478]|3[1-578]|5[13-5]|7[13-579])\\d{8,9}
            </nationalNumberPattern>
          </generalDesc>
          <mobile>
            <possibleLengths national="[10-11]"/>
          </mobile>
          <availableFormats>
            <numberFormat pattern="(\\d{2})(\\d{4,5})(\\d{4})">
              <format>($1) $2-$3</format>
            </numberFormat>
          </availableFormats>
        </territory>
        <territory id="001" countryCode="800">
          <generalDesc>
            <nationalNumberPattern>\\d{8}</nationalNumberPattern>
          </generalDesc>
        </territory>
      </territories>
    </phoneNumberMetadata>
""")


def test_parse_metadata_xml_extracts_sorted_iso_regions():
    entries = parse_metadata_xml(FIXTURE_XML)
    # Non-ISO "001" should be skipped by default
    assert [e.region for e in entries] == ["BR", "US"]

    br, us = entries
    assert br.calling_code == 55
    assert br.is_main_country is True
    assert br.national_prefix == "0"
    assert br.length_bitmask == ((1 << 10) | (1 << 11))
    assert "\n" not in br.general_pattern
    assert " " not in br.general_pattern
    assert br.format_pattern == r"(\d{2})(\d{4,5})(\d{4})"
    assert br.format_rule == "($1) $2-$3"

    assert us.calling_code == 1
    assert us.length_bitmask == (1 << 10)
    assert us.leading_digits == "[2-9]"
    assert us.intl_format_rule == "$1-$2-$3"


def test_parse_metadata_xml_region_filter():
    entries = parse_metadata_xml(FIXTURE_XML, regions={"US"})
    assert [e.region for e in entries] == ["US"]


def test_render_header_contains_constexpr_tables():
    entries = parse_metadata_xml(FIXTURE_XML)
    header = render_header(entries)
    assert "struct CountryMetadata" in header
    assert "constexpr std::array<CountryMetadata, 2> kCountriesByRegion" in header
    assert "constexpr std::array<CallingCodeIndex, 2> kCallingCodes" in header
    assert "find_country_by_region" in header
    assert "find_countries_by_calling_code" in header
    # Calling codes must be sorted ascending: 1 (US) before 55 (BR)
    idx_1 = header.index("{1, ")
    idx_55 = header.index("{55, ")
    assert idx_1 < idx_55



def test_parse_metadata_xml_empty_and_missing_region_filter():
    empty_xml = "<phoneNumberMetadata><territories></territories></phoneNumberMetadata>"
    assert parse_metadata_xml(empty_xml) == []
    assert parse_metadata_xml(FIXTURE_XML, regions={"ZZ"}) == []
