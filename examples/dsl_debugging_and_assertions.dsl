// @playground id=dsl_debugging_and_assertions label="DSL Debugging & Assertions" html=dsl_syntax_and_composition.html scraper=debugging_and_assertions
// Portable debug, snapshot/diff, slot inspection, and assertion steps
debugging_and_assertions := Scraper()
  | $("header.site-header") {
      inspect_node("HEADER", depth=1, attrs=true, text=true)
      | find("h1.brand", Text) | squish | save("brand_raw")
      | dump_slots("SLOTS")
      | snapshot("before")
      | assert_not_empty("missing brand")
      | assert_match("XSel2", "unexpected brand")
      | upper -> "brand_upper"
      | assert_key("brand_upper", "missing brand_upper")
      | diff("before", "BRAND_DIFF")
      | breakpoint("after_brand")
    }
