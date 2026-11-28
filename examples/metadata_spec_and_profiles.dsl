// @playground id=metadata_spec_and_profiles label="Spec Metadata & format_metadata" html=open_metadata_standards.html scraper=spec_and_profiles
spec_and_profiles = Scraper()
  | $("html") {
      extract_meta(key="meta", format="spec", resolve_urls=true, base_url="https://example.com")
      | microdata(key="microdata", resolve_urls=true, base_url="https://example.com", format="spec")
      | extract_links(key="links", base_url="https://example.com", format="spec")
    }
  | format_metadata(profile="citation", source_key="meta", target_key="citation")
