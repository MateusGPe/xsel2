// @playground id=deobfuscation_text_and_aes label="Deobfuscation & AES-128" html=deobfuscation_and_hydration.html scraper=deobfuscation_demo
deobfuscation_demo = Scraper()
  | $("a.__cf_email__") { @"data-cfemail" | decode_cf_email -> "email" }
  | $("a.__cf_email__") { @"data-cfemail" | cf_decode_email -> "email_alias" }
  | $("span.rot13-msg") { text | rot13 -> "rot_decoded" }
  | $("span.rev-msg") { text | reverse_text -> "rev_decoded" }
  | $("span.rev-msg") { text | str_reverse -> "rev_alias" }
  | $("div.vis-msg") { visible_text | squish -> "visible" }
  | $("span.aes-hex") {
      text
      | decrypt_aes128("2b7e151628aed2a6abf7158809cf4f3c", "000102030405060708090a0b0c0d0e0f", encoding="hex", unpad=false)
      | base64_encode -> "aes_b64"
    }
