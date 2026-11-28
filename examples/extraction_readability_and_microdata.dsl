// @playground id=extraction_readability_and_microdata label="Readability & Microdata" html=structured_extraction.html scraper=readability_and_microdata
readability_and_microdata = Scraper()
  | $("html") {
      readability(key="article", include_html=false, include_headings=true, min_text_len=25)
      | microdata(key="microdata", resolve_urls=true, base_url="https://shop.example.com")
    }
