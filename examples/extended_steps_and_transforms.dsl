// @playground group="Extended Steps" title="DOM Traversal, Parsing, URLs, Crypto & JSON"

extended_steps_and_transforms = Scraper()
  .eidos_fit(key="eidos_items", mode="list", save_model_key="eidos_rules")
  .eidos_distill(key="eidos_summary", format="html", top_k=2)
  .eidos_extract(
    '{"baseline":{"centroid_simhash":"13c6344f331e00f1","train_doc_count":1,"train_record_count_max":3,"train_record_count_min":3,"train_record_count_total":3},"container":{"anchor_path":[{"required_classes":[],"required_id":"","sibling_index_fallback":0,"tag_name":"body"},{"required_classes":["catalog"],"required_id":"","sibling_index_fallback":0,"tag_name":"main"},{"required_classes":["specs"],"required_id":"","sibling_index_fallback":5,"tag_name":"ul"}],"landmark":{"down_tags":["ul"],"lca_up_steps":1,"tag_name":"h1","text":"Extended Steps Showcase"},"static_attrs":[],"static_classes":["specs"],"tag_name":"ul"},"enable_landmark_anchoring":true,"enable_weighted_stm":true,"enable_wrapper_contraction":true,"ignore_hashed_classes":true,"is_doc_root_fallback":false,"metadata":{"version_hash":"24bd8decbb233096"},"min_slot_entropy":0.05000000074505806,"record_schema":{"children":[],"class_slot_id":-1,"dynamic_attrs":[],"has_dynamic_classes":false,"is_optional":false,"is_repeating":false,"is_virtual_record":false,"static_attrs":[],"static_classes":[],"static_text":"","tag_name":"li","text_slot_id":0},"region_name":"ul.specs","simhash_max_hamming":12,"similarity_threshold":0.6499999761581421,"slots":[{"coverage":1.0,"inferred_type":0,"name":"item","required":false,"shannon_entropy":1.0,"slot_id":0}],"stride":1,"version":1}',
    key="eidos_extracted"
  )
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
