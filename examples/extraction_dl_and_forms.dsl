// @playground id=extraction_dl_and_forms label="DL & Forms Extraction" html=structured_extraction.html scraper=dl_and_forms
dl_and_forms = Scraper()
  | $("dl.specs") {
      dl(key="specs", normalize_keys=true, trim_values=true, collapse_single=true)
    }
  | $("body") {
      forms(key="forms", include_hidden=true, include_options=true, base_url="https://shop.example.com")
    }
