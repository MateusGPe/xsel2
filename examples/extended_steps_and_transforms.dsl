// @playground group="Extended Steps" title="DOM Traversal, Parsing, URLs, Crypto & JSON"

extended_steps_and_transforms = Scraper()
  .$("main.catalog") {
    headings(key="toc", min_level=1, max_level=2)
    | lists(key="specs_lists", nested=true)
  }
  .$("span.badge") {
    closest(".product-card", attr="data-sku") -> "sku"
    | parent(attr="class") -> "parent_class"
  }
  .$("h2") {
    siblings("p", direction="next") | squish -> "intro_notes"
  }
  .$("a.item-link") {
    @href | normalize_url() | set_query_param("page", "2") | merge_query_params({"lang": "en"}) -> "url"
  }
  .$(".query") { text | url_encode(space_as_plus=true) -> "encoded_q" }
  .$(".decoded") { text | url_decode() -> "decoded_q" }
  .$(".price") { text | parse_price(key="price", default_currency="USD") }
  .$(".size") { text | parse_bytes(unit="mib", key="size_mib") }
  .$(".views") { text | parse_number(key="si_val", si=true) }
  .$(".dt") { text | format_date("%Y/%m/%d", key="dt_fmt") }
  .$(".bio") { text | truncate(12, "...") -> "short_bio" }
  .$(".ctrl") { text | strip_control_chars(keep_newlines=false) -> "clean_ctrl" }
  .$(".hex-in") { text | hex_encode() -> "hex_out" }
  .$(".hex-raw") { text | hex_decode() -> "hex_decoded" }
  .$(".hex-in") { text | hmac_sha256("secret") -> "hmac" }
  .$(".tags") { text | regex_split("[,;]+") | trim -> "tags" }
  .$(".tags") { text | regex_count("[a-z0-9+]+") | set("tag_count", type="int") }
  .$("ul.specs") { find_all("li", Text) | filter_all(["NVMe", "SSD", "16GB"]) -> "filtered" }
  .$("pre.flat-data") {
    text | json_parse()
    | unflatten_keys(".")
    | group_by("items", "cat", "grouped")
    | json_pointer("/user/name", key="user_name")
    | json_merge_patch('{"patched": true}')
    | json_patch('[{"op":"replace","path":"/user/name","value":"Ada Lovelace"}]')
  }
