// @playground id=extraction_links_and_media label="Links & Media Extraction" html=structured_extraction.html scraper=links_and_media
links_and_media = Scraper()
  | $("html") {
      extract_links(key="links_info", base_url="https://shop.example.com", unique=true, include_rel_links=true)
      | extract_media(key="media", base_url="https://cdn.example.com", parse_srcset=true)
    }
