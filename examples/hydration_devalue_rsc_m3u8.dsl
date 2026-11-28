// @playground id=hydration_devalue_rsc_m3u8 label="Hydration & HLS (Nuxt, RSC, M3U8)" html=deobfuscation_and_hydration.html scraper=hydration_demo
hydration_demo = Scraper()
  | $("script#__NUXT_DATA__") { text | parse_devalue("nuxt") }
  | $("script.rsc-stream") { text | parse_rsc("rsc") }
  | $("pre.hls-playlist") { text | parse_m3u8("hls") }
