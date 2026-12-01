// @playground html=text_and_encoding.html label="Phone Extraction & Formatting"

phone_extraction = Scraper()
  .$("div.phones") {
    find_all("span.raw", Text) | format_phone(default_country="US", style="e164") -> "formatted"
    | find("p.contact", Text) | extract_phones(default_country="US", style="international") -> "extracted"
  }
