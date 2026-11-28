// @playground id=metadata_rdfa_mf2_coins label="RDFa, Microformats2 & COinS" html=open_metadata_standards.html scraper=rdfa_mf2_coins
rdfa_mf2_coins = Scraper()
  | $("body") {
      rdfa(key="rdfa", resolve_urls=true, base_url="https://example.com", format="common")
      | microformats(key="mf2", base_url="https://example.com", format="spec")
      | coins(key="coins", format="common")
    }
