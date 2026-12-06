---
title: Pipeline Steps Reference
description: Complete reference of all xsel2 pipeline steps across DOM, text, URL, regex, Aho-Corasick, JS digger, JSON/CSV, and control flow.
---

## DOM & Selection

| Step | Parameters & Defaults | Aliases / Sugar | Mutates |
| --- | --- | --- | --- |
| `select` | `(selector, key="")` | `$("...")`, `$ "..."`, `select(...) { ... }` | Top-level `Extractor`, or relative `each` inside `{ ... }` |
| `text` | `(own_text=false)` | — | Appends to `values` |
| `attr` | `(attr_name)` | `@attr`, `@"attr"`, `@("attr")`, `@[...]` | Appends to `values` |
| `find` | `(selector, type=Value.Text, attr="", squish=true, required=false)` | — | Appends first match to `values` |
| `find_all` | `(selector, type=Value.Text, attr="", squish=false, required=false)` | — | Appends all matches to `values` |
| `extract_fields` | `(spec, allow_empty=false)` | `fields` | Writes directly to `dict` |
| `html` | `(outer=false)` | `inner_html` | Appends to `values` |
| `outer_html` | `()` | — | Appends to `values` |
| `tag_name` | `()` | — | Appends to `values` |
| `classes` | `()` | — | Appends to `values` |
| `attrs` | `(data_only=false)` | — | Writes to `dict` |

### `select(selector, key="")`
- **Sugar**: `$("sel")`, `$ "sel"`, `select("sel") { ... }`, `$("sel") { ... }`
- **Behavior**: Starts a new `Extractor` group on the `ScraperBuilder` at top level, or a relative nested `each(...)` extractor when placed inside `{ ... }`.
  - `selector` (`string`, required): CSS selector. Passing `""` targets the root node (at top level) or current node (inside `{ ... }`). Invalid CSS syntax throws `std::runtime_error` at parse time.
  - `key` (`string`, default `""`): Optional dot-path (e.g., `"product.items"`) under which this extractor's output is merged.
- **Caveats**:
  - At top level, `select` queries from the document root. If `selector` matches 0 nodes, that extractor is skipped (though subsequent top-level dict/JSON transforms and `finalize { ... }` still run).
  - Inside `{ ... }`, a nested `select(...) { ... }` or `$(...) { ... }` **requires** a `{ ... }` block and compiles to `each(...)`, querying **relative to the current node**.
- **Example**: `$("div.card", "cards") { find(".title") | trim -> "title" }`

### `text(own_text=false)`
- **Behavior**: Extracts text from the current `Node` and appends it to `values`.
  - `own_text` (`bool`, default `false`): When `false`, extracts full recursive subtree text (`node.Text()`). When `true`, extracts only direct text-node children (`node.OwnText()`).
- **Caveats**: Appends `""` if `node` is invalid or has no text.
- **Example**: `$("p.summary") { text(own_text=true) | squish -> "summary" }`

### `attr(attr_name)`
- **Sugar**: `@href`, `@"data-id"`, `@("data-id")`, `@["data-src", "src"]`
- **Behavior**: Extracts attribute `attr_name` (`string` or `list<string>`) from the current `Node` and appends it to `values`.
  - When `attr_name` is a single string, appends `node.Attribute(attr_name).value_or("")`.
  - When `attr_name` is a list of strings (fallback mode), checks each attribute name in order and appends the **first non-empty** attribute value (or `""` if none match).
- **Example**: `$("img.hero") { @["data-src", "src"] | resolve_url("https://shop.example") -> "hero_img" }`

### `find(selector, type=Value.Text, attr="", squish=true, required=false)`
- **Parameters**:
  - `selector` (`string`, required): CSS selector matched via zero-allocation pre-order DFS from the current `Node` (or `NextSiblings()` when `type` is `Value.Adjacent`).
  - `type` (`Value` enum, optional): Defaults to `Value.Text`, or **automatically defaults to `Value.Attribute`** when `attr` is non-empty and `type` is omitted/`null`. Supports `Value.Text` (`Text`/`text`), `Value.OwnText` (`OwnText`/`own_text`), `Value.Attribute` (`Attribute`/`attr`), `Value.ElementExists` (`ElementExists`/`exists`), `Value.AttributeExists` (`AttributeExists`/`attr_exists`), and `Value.Adjacent` (`Adjacent`/`adjacent`).
  - `attr` (`string | list<string>`, default `""`): Attribute name or fallback list for `Value.Attribute` / `Value.AttributeExists`.
  - `squish` (`bool`, default `true`): Normalizes extracted whitespace inline (`TextNormalized` / `OwnTextNormalized` / `normalizeHtmlText`).
  - `required` (`bool`, default `false`): Optional by default (0 matches appends nothing and leaves existing `values` intact). When `true`, throws `std::runtime_error` if no match yields a non-empty value (ignored for `ElementExists` / `AttributeExists`, which always push `"true"`/`"false"`).
- **Behavior**: Stops traversal immediately upon finding the first matching descendant that produces a non-empty value and appends that single value to `values`.
- **Examples**:
  - `$("article") { find("h1") -> "title" }`
  - `$("article") { find("img.thumb", attr=["data-src", "src"]) -> "thumb" }`
  - `$("article") { find(".subtitle") ?? "N/A" -> "subtitle" }`

### `find_all(selector, type=Value.Text, attr="", squish=false, required=false)`
- **Parameters**: Same as `find`, except `squish` defaults to `false`.
- **Behavior**: Evaluates `selector` relative to the current `Node` (or `NextSiblings()` when `type` is `Value.Adjacent`) and appends **every** matching non-empty value to `values` (or `"true"`/`"false"` for `ElementExists`/`AttributeExists`).
- **Caveats**: Optional by default (`required=false`); passing `required=true` makes 0 matches for non-existence types throw `std::runtime_error`.
- **Example**: `$("body") { find_all("a.tag") | trim -> "tags" }`

### `extract_fields(spec, allow_empty=false)` / `fields`
- **Parameters**:
  - `spec` (`object`, required): Map of `{output_key: selector_string_or_field_spec}` where each value is either a CSS selector string (`"h1"`) or an options object `{sel|selector, type, attr, squish, trim, first, cast|as|to, default, join}`:
    - `sel` / `selector` (`string`, required): CSS selector.
    - `type` (`Value`, default `Value.Text`, or `Value.Attribute` automatically if `attr` is specified without `type`).
    - `attr` (`string | list<string>`): Attribute name or fallback list.
    - `squish` (`bool`, default `true`): Normalize whitespace runs.
    - `trim` (`bool`, default `false`): Trim leading/trailing ASCII whitespace when `squish=false`.
    - `first` (`bool`, default `true`): Stop after the first matching element (`true`) or collect all matches (`false`).
    - `cast` / `as` / `to` (`string`, default `"string"`): Type coercion (`"string"`, `"int"`, `"float"`, `"number"`, `"bool"`, `"auto"`).
    - `default` (any DSL/JSON value): Fallback written when no match is found.
    - `join` (`string`): Join multiple matches into a single string before coercing and writing.
  - `allow_empty` (`bool`, default `false`): Passed via `InsertOptions` when writing fields into `dict`.
- **Behavior**: Walks the current node's subtree once in a single pre-order traversal, retiring each `first=true` field as soon as it matches, and writes all extracted fields directly into `dict` (without modifying `values`).
- **Caveats**: For `ElementExists` and `AttributeExists`, writes native JSON booleans (`true`/`false`) unless `cast`/`as`/`to` is explicitly set.
- **Example**:
  ```xsel2
  $("html") {
    fields({
      title: "h1",
      views: { sel: ".views", squish: true, cast: "int" },
      cover: { sel: "img.pic", attr: ["data-src", "src"] },
      has_badge: { sel: ".badge", type: exists }
    })
  }
  ```

### `html(outer=false)` / `inner_html` & `outer_html()`
- **Behavior**: Serializes the current node's HTML via `libxml2` `htmlNodeDump` and appends it to `values`.
  - `html(outer=false)` (`inner_html` alias): dumps all child nodes (`outer=false`) or the node itself (`outer=true`).
  - `outer_html()`: canonical shorthand for `html(outer=true)`.
- **Example**: `$("div.rich") { inner_html -> "body_html" }`

### `tag_name()`
- **Behavior**: Appends the current node's HTML/XML tag name (e.g., `"div"`, `"h1"`) to `values`.
- **Example**: `$("main > *") { tag_name -> "tag" }`

### `classes()`
- **Behavior**: Splits the current node's `class` attribute and appends each CSS class name to `values`.
- **Example**: `$("button.primary") { classes -> "btn_classes" }`

### `attrs(data_only=false)`
- **Behavior**: Writes all attributes of the current node directly into `dict` as string key/value pairs (does not modify `values`).
  - `data_only` (`bool`, default `false`): When `true`, writes only attributes whose name starts with `"data-"`.
- **Caveats**: Uses `insert_into_json` with default `InsertOptions` (`nested_path=true`, `UniqueSuffix` on collision).
- **Example**: `$("div.item") { attrs(data_only=true) }`

---

## Text Normalization & Manipulation

All steps in this section operate in-place on `values` (except `split`, which expands `values`, and `join`, which collapses `values` to 1 item).

| Step | Parameters & Defaults | Aliases | Notes |
| --- | --- | --- | --- |
| `trim` | `()` | `strip` | Trims ASCII whitespace `" \t\n\r\f\v"` |
| `squish` | `()` | `clean`, `normalize_whitespace` | Trims & collapses whitespace runs |
| `lower` | `()` | — | Lowercases each value |
| `upper` | `()` | — | Uppercases each value |
| `unescape` | `(url_decode=true)` | — | Decodes `\n`, `\uXXXX`, and optional `%XX` |
| `replace` | `(from, to="", first_only=false)` or `(mapping)` | — | Replaces **all** occurrences by default (or single-pass AC via dict) |
| `split` | `(delimiter, keep_empty_parts=false)` | — | Splits each value into multiple items |
| `join` | `(delimiter)` | — | Joins all `values` into 1 string |
| `prepend` | `(prefix)` | — | Prepends `prefix` to each value |
| `append` | `(suffix)` | — | Appends `suffix` to each value |
| `drop_empty` | `(also_trim=true)` | — | Removes empty (or whitespace-only) items |
| `substring` | `(start_pos, length=null)` | — | Byte-indexed slice with negative support |
| `strip_comments` | `(multiline=true, single_line=true)` | — | Strips `/* ... */` and `// ...` |
| `strip_tags` | `()` | — | Strips `<...>` HTML/XML tags |
| `base64_encode` | `(urlsafe=false)` | — | Standard or URL-safe Base64 encode |
| `base64_decode` | `(urlsafe=false)` | — | Standard or URL-safe Base64 decode |
| `hash` | `(algo="fnv1a64")` | — | `"fnv1a64"` or `"sha256"` hex digest |
| `slugify` | `(separator="-", max_len=null)` | — | Lowercase ASCII URL slug |
| `map_values` | `(mapping, default_val=null)` | — | $O(1)$ exact-string lookup replacement |
| `unescape_html` | `()` | — | Decodes HTML entities to UTF-8 |
| `parse_srcset` | `(mode="largest")` | — | Picks `"largest"`/`"best"`, `"smallest"`, or `"all"` URLs |
| `css_url` | `()` | — | Extracts URLs from CSS `url(...)` declarations |
| `decode_cf_email` | `()` | `cf_decode_email` | Decodes Cloudflare `data-cfemail` / `email-protection#...` hex strings |
| `rot13` | `()` | — | Applies ASCII ROT13 cipher in place |
| `reverse_text` | `()` | `str_reverse` | Reverses each string by UTF-8 codepoints |
| `visible_text` | `()` | — | Extracts visible DOM text, stripping hidden noise and resolving `rtl`/flex `order`/`attr()` |
| `parse_devalue` | `(objname="", strict=true)` | — | Resolves Nuxt 3 `__NUXT_DATA__` flat-array index payloads into `dict` |
| `parse_rsc` | `(objname="", strict=true)` | — | Reassembles Next.js App Router Flight (`self.__next_f.push`) into `dict` |
| `parse_m3u8` | `(objname="", strict=true)` | — | Parses HLS `.m3u8` master/media playlists into `dict` |
| `decrypt_aes128` | `(key, iv="", encoding="raw", unpad=true)` | — | Decrypts AES-128-CBC values (`XSEL_USE_AES=ON`) |

### `trim()` / `strip`
- **Behavior**: Strips leading and trailing ASCII whitespace (`" \t\n\r\f\v"`) from each string in `values`.
- **Example**: `$("h1") { text | strip -> "title" }`

### `squish()` / `clean` / `normalize_whitespace`
- **Behavior**: Strips leading/trailing whitespace and collapses internal whitespace runs into single spaces (`normalizeHtmlText`).
- **Example**: `$("p") { text | clean -> "body" }`

### `lower()` & `upper()`
- **Behavior**: Converts each string in `values` to lowercase (`lower`) or uppercase (`upper`).
- **Example**: `$("span.code") { text | upper -> "code" }`

### `unescape(url_decode=true)`
- **Behavior**: Decodes C/JSON backslash escapes (`\n`, `\r`, `\t`, `\b`, `\f`, `\\`, `\"`, `\'`, `\/`, `\uXXXX` including UTF-16 surrogate pairs) and, when `url_decode=true`, decodes `%XX` hex sequences.
- **Caveats**: Does **not** decode HTML entities like `&amp;` (those are already decoded by `libxml2` when extracting `text`/`attr`). Note `url_decode` does not convert `+` to space (unlike `query_param`).
- **Example**: `$("script") { text | unescape(url_decode=false) -> "raw" }`

### `replace(from, to="", first_only=false)` / `replace(mapping)`
- **String mode (`from`, `to=""`, `first_only=false`)**: Replaces **all occurrences** of `from` with `to` in each string by default (`first_only=false`). Pass `first_only=true` to replace only the first occurrence. No-op if `from` is `""`.
- **Mapping mode (`mapping` or `{"old": "new", ...}` / JSON string)**: Simultaneous single-pass Aho-Corasick replacement across all keys in `mapping`. Overlapping matches resolve by leftmost-longest.
- **Examples**:
  - `$("span") { text | replace(",", "") -> "clean_num" }`
  - `$("p") { text | replace({"&": "and", "@": "at"}) -> "clean" }`

### `split(delimiter, keep_empty_parts=false)`
- **Behavior**: Splits every string in `values` by `delimiter` (`string`, required, non-empty) and flattens all parts into `values`.
- **Caveats**: Passing `delimiter=""` throws `std::runtime_error` at parse/construction time.
- **Example**: `$("p.csv") { text | split(",") | trim -> "items" }`

### `join(delimiter)`
- **Behavior**: Concatenates all strings in `values` into a single string separated by `delimiter` (`string`, required). No-op if `values` is empty.
- **Example**: `$("body") { find_all("li", Text) | join(" | ") -> "list_str" }`

### `prepend(prefix)` & `append(suffix)`
- **Behavior**: Prepends `prefix` or appends `suffix` to every string in `values`.
- **Example**: `$("a") { @href | prepend("https://example.com") -> "url" }`

### `drop_empty(also_trim=true)`
- **Behavior**: Removes empty strings from `values`. When `also_trim=true`, trims each string in-place first, so whitespace-only items are also dropped.
- **Example**: `$("body") { find_all("p", Text) | drop_empty -> "paragraphs" }`

### `substring(start_pos, length=null)`
- **Behavior**: Extracts a byte-indexed substring from each string in `values`.
  - `start_pos` (`int`, required): Supports negative indices (counts from end of string; clamped to `0` if `-start_pos >= len`).
  - `length` (`int | null`, default `null`): When `null`, takes to end of string. When `> 0`, takes up to `length` bytes. When `== 0`, clears the string. When `< 0`, trims `abs(length)` bytes from the end of the string (Python-style slice end).
- **Caveat**: Operates on raw UTF-8 **bytes**, not Unicode codepoints.
- **Example**: `$("span.sku") { text | substring(4, -1) -> "sku_core" }`

### `strip_comments(multiline=true, single_line=true)`
- **Behavior**: Strips `/* ... */` (`multiline=true`) and/or `// ...` (`single_line=true`) comments from each value while respecting quoted strings.
- **Example**: `$("script") { text | strip_comments -> "clean_js" }`

### `strip_tags()`
- **Behavior**: Strips `<...>` HTML/XML tags from each string in `values`, respecting quoted attributes inside tags.
- **Example**: `$("div.raw") { html | strip_tags | clean -> "plain" }`

### `base64_encode(urlsafe=false)` & `base64_decode(urlsafe=false)`
- **Behavior**: Encodes or decodes each string in `values` using standard Base64 (`urlsafe=false`) or URL-safe Base64 (`urlsafe=true`).
- **Caveats**: `base64_decode` throws `std::runtime_error` on invalid Base64 input.
- **Example**: `$("span.token") { text | base64_decode(urlsafe=true) -> "payload" }`

### `hash(algo="fnv1a64")`
- **Behavior**: Replaces each string in `values` with its lowercase hex digest.
  - `algo`: `"fnv1a64"` / `"fnv1a"` (16 hex chars) or `"sha256"` / `"sha-256"` (64 hex chars). Unknown `algo` throws.
- **Example**: `$("h1") { text | hash("sha256") -> "title_hash" }`

### `slugify(separator="-", max_len=null)`
- **Behavior**: Lowercases ASCII letters, keeps `[a-z0-9]`, replaces runs of other bytes with `separator`, strips leading/trailing `separator`, and optionally truncates to `max_len` (without leaving a trailing `separator`).
- **Caveat**: Non-ASCII characters are treated as separators; pair with `strip_accents()` first for accented Latin text!
- **Example**: `$("h1") { text | strip_accents | slugify(max_len=40) -> "slug" }`

### `map_values(mapping, default_val=null)`
- **Parameters**:
  - `mapping` (`object | JSON string`, required): Exact-match string mapping `{old: new}`. Non-string values are coerced via `json_to_string`.
  - `default_val` (`string | null`, default `null`): Replacement string when a value is not in `mapping`. When `null`, unmatched values remain unchanged.
- **Behavior**: Performs an $O(1)$ hash-table lookup on each string in `values`.
- **Example**: `$(".status") { text | lower | map_values({"in stock": "available", "sold out": "unavailable"}, default_val="unknown") -> "status" }`

### `unescape_html()`
- **Behavior**: Decodes named HTML entities (`&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`, `&nbsp;`, `&ndash;`, `&mdash;`, `&hellip;`, `&copy;`, `&reg;`, `&trade;`, `&laquo;`, `&raquo;`, `&lsquo;`, `&rsquo;`, `&ldquo;`, `&rdquo;`, `&bull;`, `&middot;`, `&euro;`, `&pound;`, `&yen;`, `&cent;`, `&times;`, `&divide;`, `&plusmn;`) and decimal/hex numeric character references (`&#NNN;`, `&#xHHH;`) to UTF-8 in `values`.
- **Caveat**: Unknown entities and invalid codepoints (`0`, surrogates, `> 0x10FFFF`) are preserved literally.
- **Example**: `$("script") { text | unescape_html -> "decoded" }`

### `parse_srcset(mode="largest")`
- **Parameters**:
  - `mode` (`string`, default `"largest"`): `"largest"` (or `"best"`), `"smallest"`, or `"all"` (case-insensitive; unknown value throws `std::invalid_argument`).
- **Behavior**: Parses HTML `srcset` attributes (`url 2x`, `url 1080w`, or bare `url` weighted as `1.0`) and replaces `values` with the selected candidate URL(s). Drops items with no valid candidates.
- **Example**: `$("img.cover") { @srcset | parse_srcset("largest") -> "cover_hd" }`

### `css_url()`
- **Behavior**: Runs a case-insensitive RE2 scan for `url(...)` declarations (double-quoted, single-quoted, or unquoted) across every string in `values` and replaces `values` with all extracted non-empty URLs.
- **Example**: `$("div.hero") { @style | css_url | first -> "bg_image" }`

### `decode_cf_email()` / `cf_decode_email`
- **Behavior**: Decodes Cloudflare email-protection XOR-obfuscated hex strings (either raw `data-cfemail` hex or `/cdn-cgi/l/email-protection#<hex>` URLs) in `values`. Invalid/non-hex inputs are preserved unchanged.
- **Credits**: [Usama Ejaz](https://usamaejaz.com/cloudflare-email-decoding/)
- **Example**: `$("a.__cf_email__") { @"data-cfemail" | decode_cf_email -> "email" }`

### `rot13()` & `reverse_text()` / `str_reverse`
- **Behavior**: `rot13` rotates ASCII `[A-Za-z]` by 13 positions in-place. `reverse_text` reverses each string in `values` by UTF-8 codepoints (unlike `reverse()`, which reverses the `values` list order).
- **Example**: `$("span.rtl") { text | reverse_text -> "email" }`

### `visible_text()`
- **Behavior**: Extracts visible text from the current DOM node, skipping HTML comments, `<script>`/`<style>`/`<noscript>`/`<template>`, `hidden` attributes, and inline `style` hiding (`display: none`, `visibility: hidden`, `opacity: 0`, `font-size: 0`). Reverses UTF-8 codepoints for `direction: rtl; unicode-bidi: bidi-override`, reorders flex children by inline `order: <int>`, and resolves simple `<style>` `::before`/`::after` `content: attr(...)` rules.
- **Example**: `$("span.contact") { visible_text -> "contact" }`

### `parse_devalue(objname="", strict=true)` & `parse_rsc(objname="", strict=true)`
- **Behavior**: `parse_devalue` resolves Nuxt 3 `__NUXT_DATA__` flat-array index references (including `ShallowReactive`, `Reactive`, `Ref`, `Set`, `Map`, `Date`, `BigInt`, and negative sentinels) into `dict`. `parse_rsc` extracts and concatenates `self.__next_f.push([n, "..."])` chunks (or raw Flight lines), resolves `$` references, and stores the JSON in `dict`.
- **Example**: `$("script#__NUXT_DATA__") { text | parse_devalue("nuxt") }`

### `parse_m3u8(objname="", strict=true)` & `decrypt_aes128(key, iv="", encoding="raw", unpad=true)`
- **Behavior**: `parse_m3u8` parses HLS media/master `.m3u8` playlists into `dict` (`type`, `media_sequence`, `keys`, `segments` with 128-bit `derived_iv` per RFC 8216, and `variants`). `decrypt_aes128` (enabled when `XSEL_USE_AES=ON`) decrypts AES-128-CBC values using 32-char hex `key`/`iv`, `"raw"`/`"base64"`/`"hex"` `encoding`, and optional PKCS#7 unpadding.

---

## URL & Web Normalization

URL steps process `values` (and `dict` for `query_params`) via `libxml2`'s RFC 3986 URI parser (`xmlBuildURI`, `xmlParseURI`, `xmlSaveUri`). `query_params`, `strip_query`, and `filter_urls` also include fallbacks for URLs with unencoded `[` or `]` in query strings.

| Step | Parameters & Defaults | Aliases | Notes |
| --- | --- | --- | --- |
| `resolve_url` | `(base_url)` | `url_join` | Resolves relative URLs against `base_url` |
| `url_part` | `(part)` | — | Extracts `scheme`, `host`, `port`, `path`, `query`, or `fragment` |
| `query_param` | `(name, default_val="")` | — | Extracts & URL-decodes query param (`+` → space) |
| `query_params` | `(mapping, default_val="")` | — | Multi-param query extraction into `dict`, clears `values` |
| `strip_query` | `(keep_params=[], drop_params=[])` | — | Strips all, non-whitelisted, or blacklisted query params (supports `*` globs) |
| `filter_urls` | `(allowed_domains=[], blocked_domains=[], allowed_schemes=["http", "https"], same_origin_of="")` | — | Filters `values` by scheme, domain suffix, and origin |

### `resolve_url(base_url)` / `url_join`
- **Behavior**: Resolves each non-empty string in `values` against `base_url`. No-op if `base_url` is `""` or value is `""`.
- **Example**: `$("a") { @href | url_join("https://example.com/docs/") -> "url" }`

### `url_part(part)`
- **Behavior**: Replaces each URL in `values` with the requested component (`"scheme"`, `"host"`, `"port"`, `"path"`, `"query"`, `"fragment"`, case-insensitive). Clears invalid URLs or missing parts to `""`. Unknown `part` throws at parse time.
- **Example**: `$("a") { @href | url_part("host") -> "domain" }`

### `query_param(name, default_val="")`
- **Behavior**: Extracts the first query parameter matching `name` (after URL-decoding keys and values, with `+` → space). Replaces the value with `default_val` if the URL has no query or `name` is absent.
- **Example**: `$("a") { @href | query_param("utm_source", "direct") -> "source" }`

### `query_params(mapping, default_val="")`
- **Parameters**:
  - `mapping` (`list<string> | string | object`, required): Either a list `["id", "page"]` (writes to `dict["id"]`, `dict["page"]`) or an object `{"utm_source": "meta.source"}` mapping query parameter names to dot-path target keys.
  - `default_val` (`string`, default `""`): Fallback written for missing parameters when `default_val != ""`.
- **Behavior**: Parses the query string of each URL in `values` once (URL-decoding keys/values with `+` → space; tolerating unencoded `[`/`]`), inserts extracted parameters into `dict`, and **clears `values`** (wrap in `tee { ... }` if you still need the URL afterwards).
- **Example**: `$("a.track") { @href | query_params({"id": "item_id", "utm_source": "source"}) }`

### `strip_query(keep_params=[], drop_params=[])`
- **Behavior**: Filters query parameters on each URL in `values` while preserving scheme, host, path, and fragment:
  - If both `keep_params` and `drop_params` are empty: removes the entire query string.
  - If `keep_params` is non-empty: retains only parameters whose decoded key matches any pattern in `keep_params`.
  - If `drop_params` is non-empty: drops parameters whose decoded key matches any pattern in `drop_params` (applied after `keep_params`).
  - Both lists accept `*` wildcards (e.g., `drop_params=["utm_*", "fbclid"]`) or a single scalar string.
- **Example**: `$("a") { @href | strip_query(drop_params=["utm_*", "ref"]) -> "clean_url" }`

### `filter_urls(allowed_domains=[], blocked_domains=[], allowed_schemes=["http", "https"], same_origin_of="")`
- **Parameters**:
  - `allowed_domains` (`list<string> | string`, default `[]`): Allowed hostnames (exact or `.subdomain` suffix match, case-insensitive). Empty allows any domain.
  - `blocked_domains` (`list<string> | string`, default `[]`): Blocked hostnames (exact or `.subdomain` suffix match).
  - `allowed_schemes` (`list<string> | string`, default `["http", "https"]`): Permitted URL schemes (case-insensitive). Pass `[]` to disable scheme filtering.
  - `same_origin_of` (`string`, default `""`): Reference URL whose `(scheme, host, port)` must match. Throws `std::invalid_argument` if non-empty and invalid.
- **Behavior**: Retains only non-empty URLs in `values` passing all configured scheme, origin, allowlist, and blocklist checks.
- **Example**: `$("body") { find_all("a", Attribute, "href") | resolve_url("https://shop.example/p") | filter_urls(same_origin_of="https://shop.example") -> "internal_links" }`

---

## Regex, Aho-Corasick & Filtering

| Step | Parameters & Defaults | Aliases | Engine |
| --- | --- | --- | --- |
| `regex_replace` | `(pattern, replacement, flags=null)` | `sub` | RE2 |
| `regex_filter` | `(pattern, negate=false, flags=null)` | `grep` | RE2 |
| `regex_extract` | `(pattern, group_index=0, flags=null)` | `extract` | RE2 |
| `regex_find_all` | `(pattern, group_index=0, flags=null)` | — | RE2 |
| `regex_groups` | `(pattern, flags=null, prefix="")` | — | RE2 |
| `filter` | `(patterns)` | — | Aho-Corasick |
| `extract_many` | `(patterns, unique=true)` | — | Aho-Corasick |

> *(Multi-pattern Aho-Corasick replacement is available directly via `replace({...})` in [Text Normalization & Manipulation](#text-normalization--manipulation).)*

> **RE2 `flags` Behavior**:
> - When `flags` is `null` or `""` (the default), RE2 runs **case-sensitive**.
> - Supported flags: `"icase"` or `"i"` (case-insensitive), `"dotall"` or `"s"` (`.` matches `\n`), `"multiline"` or `"m"` (`^`/`$` match line boundaries). Full flag words (`"icase"`, `"dotall"`, `"multiline"`) are consumed before single-letter flags (`i`/`s`/`m`), so `"multiline"` does **not** trigger `icase`, and short forms like `"im"` combine cleanly.
> - Invalid regex syntax throws `std::invalid_argument` at parse time.

### `regex_replace(pattern, replacement, flags=null)` / `sub`
- **Behavior**: Runs `RE2::GlobalReplace` on every string in `values`. Supports RE2 backreferences `\1`, `\2`, etc. in `replacement`.
- **Example**: `$(".price") { text | sub("[^0-9.]", "") -> "price" }`

### `regex_filter(pattern, negate=false, flags=null)` / `grep`
- **Behavior**: Retains items in `values` where `RE2::PartialMatch` succeeds (or fails when `negate=true`).
- **Example**: `$("body") { find_all("a", Attribute, "href") | grep("^https://") -> "ext_links" }`

### `regex_extract(pattern, group_index=0, flags=null)` / `extract`
- **Behavior**: Runs unanchored `regex_.Match` on each item in `values` and replaces `values` with extracted matches:
  - `group_index == 0`: emits group `0` (full match) **and** all capturing groups `1..N` that matched.
  - `group_index < 0` (e.g., `-1`): emits capturing groups `abs(group_index)..N` (skipping group `0`). Emits nothing on non-match.
  - `group_index > 0`: emits only capturing group `group_index`, or `""` if unmatched / optional group didn't participate.
- **Example**: `$(".price") { text | extract("([0-9]+\\.[0-9]+)", 1) -> "price" }`

### `regex_find_all(pattern, group_index=0, flags=null)`
- **Behavior**: Repeatedly runs unanchored non-overlapping `RE2::Match` across every string in `values` and replaces `values` with all extracted matches:
  - `group_index == 0`: emits non-empty captures `0..N` per match.
  - `group_index < 0`: emits non-empty captures `abs(group_index)..N` per match.
  - `group_index > 0`: emits capturing group `group_index` per match (or `""` if optional group didn't participate).
- **Caveat**: Advances cursor by `1` byte on zero-length matches to avoid infinite loops.
- **Example**: `$("p.tags") { text | regex_find_all("#([a-z0-9_]+)", 1) -> "hashtags" }`

### `regex_groups(pattern, flags=null, prefix="")`
- **Parameters**:
  - `pattern` (`string`, required): RE2 regex containing named capturing groups `(?P<name>...)`.
  - `flags` (`string | null`, default `null`): RE2 flags.
  - `prefix` (`string`, default `""`): Prefix prepended to each named group when writing to `dict`.
- **Behavior**: Matches `pattern` once per item in `values`, inserts each non-empty named capture into `dict[prefix + name]`, and **clears `values`** (wrap in `tee { ... }` if you need `values` afterwards).
- **Example**: `$(".dim") { text | regex_groups("(?P<w>\\d+)x(?P<h>\\d+)", prefix="size_") }`

### `filter(patterns)`
- **Behavior**: Multi-pattern literal filter using two compiled Aho-Corasick DFAs.
  - `patterns` (`list<string>` or `string`, required, non-empty):
    - `"+foo"` or `"foo"` → include pattern (value must contain at least one include pattern, if any includes exist).
    - `"-bar"` → exclude pattern (value is dropped if it contains any exclude pattern).
- **Caveats**: Empty list throws. Empty string `""` or bare `"+"`/`"-"` entries are ignored.
- **Example**: `$("body") { find_all("li", Text) | filter(["+Pro", "-Refurbished"]) -> "items" }`

### `extract_many(patterns, unique=true)`
- **Behavior**: Finds all literal `patterns` occurring in `values` in a single Aho-Corasick pass and replaces `values` with the matched pattern strings.
  - `unique` (`bool`, default `true`): Deduplicates matched patterns across `values` when `true`.
- **Example**: `$("article") { text | extract_many(["C++20", "CMake", "RE2"]) -> "topics" }`

---

## Slicing, Ordering & Fallbacks

| Step | Parameters & Defaults | Aliases / Sugar | Notes |
| --- | --- | --- | --- |
| `first` | `(count=1)` | `limit` | Keeps first `count` items |
| `last` | `(count=1)` | `[-1]` (`last(1)`) | Keeps last `count` items |
| `nth` | `(index)` | `[i]` | Keeps item at `index` (empty if out of bounds) |
| `slice` | `(start_index, end_index_inclusive)` | — | Keeps `[start_index, end_index_inclusive]` |
| `unique` | `(preserve_order=true)` | `dedup` | Deduplicates `values` |
| `sort` | `(ascending=true, numeric=false)` | — | Lexicographical or numeric sort |
| `reverse` | `()` | — | Reverses `values` |
| `default` | `(default_value)` | `?? "val"` | Drops whitespace-only items, then sets `[default_value]` if empty |

### `first(count=1)` / `limit`, `last(count=1)`, `nth(index)`, `slice(start_index, end_index_inclusive)`
- **Behavior**: All require non-negative integer indices (`< 0` throws at parse time).
  - `first(count)`: Keeps up to `count` items from the start.
  - `last(count)`: Keeps up to `count` items from the end (preserving original relative order).
  - `nth(index)`: Keeps `[values[index]]` if `index < values.size()`, otherwise clears `values` to `[]`.
  - `slice(start, end)`: Inclusive range `[start, min(end, size - 1)]`. Throws at construction if `start > end`.
- **Example**: `$("ul") { find_all("li", Text) | slice(1, 3) -> "mid_items" }`

### `unique(preserve_order=true)` / `dedup`
- **Behavior**: Deduplicates `values`. When `preserve_order=true`, keeps first-seen order via hash set. When `false`, sorts `values` first and runs `std::unique`.
- **Example**: `$("body") { find_all(".tag", Text) | dedup -> "tags" }`

### `sort(ascending=true, numeric=false)` & `reverse()`
- **Behavior**:
  - `sort`: Lexicographical `std::sort` by default; when `numeric=true`, uses `std::stable_sort` parsing trimmed numbers via `std::from_chars` (valid numbers sort before non-numeric strings).
  - `reverse`: Reverses `values` in-place.
- **Example**: `$("body") { find_all(".score", Text) | sort(ascending=false, numeric=true) -> "scores" }`

### `default(default_value)` / `??`
- **Behavior**: First erases all items containing only whitespace (`""`, `"   "`, etc.) from `values`, then sets `[default_value]` if `values.empty()`.
- **Example**: `$(".badge") { text | ?? "none" -> "badge" }`

---

## JS / JSON Block Digger

| Step | Parameters & Defaults | Aliases | Mutates |
| --- | --- | --- | --- |
| `js_block` | `(prefix="")` | `extract_js_block` | Replaces `values` |
| `js_blocks` | `(prefixes, aliases=null)` | `extract_js_blocks` | Writes to `dict`, clears `values` |
| `parse_js` | `(objname, simplify=true)` | — | Writes to `dict`, clears `values` |

### `js_block(prefix="")` / `extract_js_block`
- **Behavior**: For each string in `values`, searches after `prefix` (if non-empty) for the first `{`, `[`, or `(` outside comments/strings and extracts the balanced block. Drops items where no balanced block is found.
- **Example**: `$("script#state") { text | js_block("window.__STATE__ =") | parse_js("state") }`

### `js_blocks(prefixes, aliases=null)` / `extract_js_blocks`
- **Parameters**:
  - `prefixes` (`list<string> | string | object`, required):
    - List or string: each entry searches for `entry` and stores under `entry` as dot-path. Entries ending in `"*"` (length > 1, e.g. `"varObj_*"`) search for `"varObj_"` and store under `"varObj"` (stripping `*` and trailing `_`).
    - Object `{prefix: target_key}`: searches for `prefix` and stores under `target_key`.
  - `aliases` (`object | null`, default `null`): Optional extra `{prefix: target_key}` mappings merged into the search list.
- **Behavior**: For each string in `values` and each `(prefix, target_key)` entry, extracts the balanced block after `prefix`, parses it via `digger::parse_object(..., simplify=true)`, inserts into `dict` at dot-path `target_key` (`InsertMode::Merge`), and clears `values`.
- **Example**: `$("script") { text | js_blocks(["app.config", "varObj_*"], aliases={"window.__USER__": "user"}) }`

### `parse_js(objname, simplify=true)`
- **Behavior**: Joins `values` with `\n`, clears `values`, and parses with `digger::parse_object(combined, simplify)`.
  - `objname` (`string`, required): Target dot-path in `dict`. If `""`, merges into `dict` root; otherwise inserts under `objname`.
  - `simplify` (`bool`, default `true`): Concatenates `+`-joined strings, unwraps redundant parens/brackets, and recursively expands `JSON.parse("...")`.
- **Example**: `$("script") { text | js_block("cfg =") | parse_js("cfg") }`

---

## Dictionary, Typed Casting, JSON/CSV & Query Steps

Dictionary and JSON transformation steps (`cast_keys` through `json_schema`) run immediately on local `dict` when inside `{ ... }` or `.( ... )`, or once on the accumulated `dest` document when placed at top level or inside `finalize { ... }`.

### Summary Table

| Step | Parameters & Defaults | Aliases / Sugar | Mutates |
| --- | --- | --- | --- |
| `set` | `(name, type="string")` | `as`, `->`, `>>` | Writes `dict`, clears `values` |
| `append_to` | `(key, allow_empty=false)` | — | Appends `dict[key]`, clears `values` |
| `count` | `(dict_key)` | — | Writes `dict`, clears `values` |
| `parse_number` | `(decimal=".", thousands=",", allow_float=true, key="", compact=false)` | `to_number` | `values` (or `dict[key]` + clears `values`) |
| `parse_duration` | `(key="", unit="seconds")` | — | `values` (or `dict[key]` + clears `values`) |
| `to_int` | `(key="", default_val=null)` | — | `values` (or `dict[key]` + clears `values`) |
| `to_float` | `(key="", default_val=null)` | — | `values` (or `dict[key]` + clears `values`) |
| `to_bool` | `(key="", default_val=null)` | — | `values` (or `dict[key]` + clears `values`) |
| `cast_keys` | `(schema)` | — | `dict` / `dest` |
| `zip_keys` | `(keys_key, values_key, target_key="")` | — | `dict` / `dest` |
| `coalesce_keys` | `(mapping, drop_sources=true)` | — | `dict` / `dest` |
| `flatten` | `()` | — | `dict` / `dest` |
| `pick_keys` | `(keys_to_keep)` | — | `dict` / `dest` |
| `omit_keys` | `(keys_to_remove)` | — | `dict` / `dest` |
| `rename_keys` | `(pairs)` | — | `dict` / `dest` |
| `merge_keys` | `(source_keys, target_key)` | — | `dict` / `dest` |
| `sort_array` | `(ascending=true)` | — | `dict` / `dest` |
| `deduplicate` | `()` | — | `dict` / `dest` |
| `jmespath` | `(expr)` | — | `dict` / `dest` |
| `jsonpath` | `(expr)` | — | `dict` / `dest` |
| `json_schema` | `(schema, strict=true, error_key="_schema_errors")` | — | Validates / writes errors |
| `format_metadata` | `(profile="common", source_key="meta", target_key="")` | — | Reshapes `meta` into standard profiles |
| `json_parse` | `(objname="", allow_comments=false, allow_trailing_comma=false, allow_inf_and_nan=false, lossless_number=false, max_nesting_depth=1024, strict=true, lenient=false)` | `json` | Writes `dict`, clears `values` |
| `json_dump` | `(pretty=false, indent=2, source_key="")` | — | Replaces `values` |
| `csv_parse` | `(objname="", assume_header=true, delimiter=",", trim=true, strict=true)` | — | Writes `dict`, clears `values` |
| `csv_dump` | `(assume_header=true, delimiter=",", trim=true, source_key="")` | — | Replaces `values` |

### `set(name, type="string")` / `as` / `->` / `>>`
- **Behavior**: Filters `values` to non-whitespace items, coerces each according to `type`, writes a scalar (1 item) or array (2+ items) to `dict` at dot-path `name`, and **clears `values`**.
  - `type` (`string`, default `"string"`): `"string"` (`"str"`), `"int"` (`"integer"`), `"float"` (`"double"`), `"number"` (`"num"`), `"bool"` (`"boolean"`), `"auto"`.
- **Caveats**:
  - Unparseable values for `"int"`/`"float"`/`"number"`/`"bool"` coerce to `null` (which is still written if it's the sole value, or inside an array).
  - `"bool"` recognizes `"true"`, `"1"`, `"yes"`, `"y"`, `"on"`, `"in stock"`, `"available"` vs `"false"`, `"0"`, `"no"`, `"n"`, `"off"`, `"out of stock"`, `"unavailable"` (case-insensitive).
  - `"auto"` only converts `"true"`, `"false"`, `"null"`, and numbers; otherwise keeps string.
- **Example**: `$(".qty") { text | set("quantity", type="int") }`

### `append_to(key, allow_empty=false)`
- **Behavior**: Appends non-empty items (or all items if `allow_empty=true`) from `values` into an array at `dict[key]` using `InsertMode::AppendToList`, and clears `values`.
- **Example**: `$("a.ref") { @href | append_to("links") }`

### `count(dict_key)`
- **Behavior**: Writes `values.size()` (as integer) to `dict[dict_key]` and **clears `values`**. Wrap in `tee { ... }` if you also want to save the items afterwards.
- **Example**: `$("ul") { find_all("li", Text) | tee { count("item_count") } -> "items" }`

### `parse_number(decimal=".", thousands=",", allow_float=true, key="", compact=false)` / `to_number`
- **Behavior**: Extracts the first numeric token from each string in `values`, stripping currency symbols/text and `thousands`, converting `decimal` to `.`, and supporting accounting parentheses `($12.50)` → `"-12.50"`.
  - `compact` (`bool`, default `false`): When `true`, expands `K` (`1e3`), `M` (`1e6`), `B` (`1e9`), `T` (`1e12`) suffixes (case-insensitive, not followed by another letter)—e.g., `"1.2M"` → `"1200000"`.
  - If `key == ""`: replaces `values` with the normalized numeric strings.
  - If `key != ""`: writes native JSON numbers to `dict[key]` and **clears `values`**.
- **Example**: `$(".views") { text | to_number(key="views", compact=true) }`

### `parse_duration(key="", unit="seconds")`
- **Parameters**:
  - `key` (`string`, default `""`): Target dot-path in `dict`.
  - `unit` (`string`, default `"seconds"`): Output unit—`"seconds"` (`"sec"`, `"s"`), `"ms"` (`"millisecond"`, `"milliseconds"`), or `"minutes"` (`"min"`, `"m"`). Unknown unit throws `std::invalid_argument`.
- **Behavior**: Parses ISO-8601 (`PT1H5M20S`, `P2DT3H`), colon (`MM:SS`, `HH:MM:SS` with optional fractional seconds), and prose (`"1h 5m 20s"`, `"12 min 30 sec"`, `"2 hours"`) durations, dropping unparseable items.
  - If `key == ""`: replaces `values` with formatted numeric strings.
  - If `key != ""`: writes native JSON ints/floats to `dict[key]` and **clears `values`**.
- **Example**: `$(".duration") { text | parse_duration(key="duration_sec", unit="seconds") }`

### `to_int(key="", default_val=null)`, `to_float(key="", default_val=null)`, `to_bool(key="", default_val=null)`
- **Behavior**: Coerces each string in `values`. Unparseable items are dropped unless `default_val` is non-null.
  - If `key == ""`: replaces `values` with stringified coerced values.
  - If `key != ""`: writes native JSON ints/floats/booleans to `dict[key]` and **clears `values`**.
- **Example**: `$(".stock") { text | to_bool(key="in_stock", default_val=false) }`

### `cast_keys(schema)`
- **Behavior**: Traverses arrays and coerces matching string fields (or string elements of array fields) matching keys in `schema` (`{key: "int"|"float"|"number"|"bool"|"auto"}`). Keys in `schema` match immediate object property names; dot-separated paths (e.g., `"parent.child"`) are not supported.
- **Example**: `cast_keys({"price": "float", "qty": "int"})`

### `zip_keys(keys_key, values_key, target_key="")`
- **Behavior**: Zips two parallel arrays `input[keys_key]` and `input[values_key]` (up to `min(len1, len2)`) into an object. If `target_key == ""`, merges pairs into the active object; otherwise writes to `out[target_key]`. No-op if either key is missing or not an array.
- **Example**: `zip_keys("spec_names", "spec_values", target_key="specs")`

### `coalesce_keys(mapping, drop_sources=true)`
- **Parameters**:
  - `mapping` (`object`, required): `{target_key: [source_path1, source_path2, ...]}` (each value may be a list or single string dot-path).
  - `drop_sources` (`bool`, default `true`): Removes single-segment (top-level) source keys from the output object unless they also appear as a `target_key`.
- **Behavior**: For each `target_key`, resolves candidate `source_path` dot-paths in order and writes the first non-null, non-empty value into `target_key` (overwriting with `nested_path=true`). Unlike `pick_keys`/`omit_keys`, source candidates support dot paths (e.g., `"meta.title"`).
- **Example**: `coalesce_keys({"title": ["og_title", "h1_title", "meta.title"]}, drop_sources=true)`

### `flatten()`
- **Behavior**: Flattens nested objects by joining keys with **`_`** (underscore, e.g., `meta_author`), and unwraps nested arrays by appending scalar values into arrays under the parent key.
- **Example**: `$("div.card") { attrs() | flatten() }`

### `pick_keys(keys_to_keep)` & `omit_keys(keys_to_remove)`
- **Behavior**: Recursively keeps only (`pick_keys`) or removes (`omit_keys`) object keys in the provided list across all nesting levels.
> [!NOTE]
> `pick_keys` and `omit_keys` match exact property names (`key`), **not dot-separated paths** (`"parent.child"`). To omit a nested property such as `@context` inside `json_ld`, specify `omit_keys(["@context"])` rather than `omit_keys(["json_ld.@context"])`.
- **Example**: `omit_keys(["@context", "raw_html"])`

### `rename_keys(pairs)`
- **Behavior**: Recursively renames object keys across all nesting levels matching exact property names (`pairs` may be an object `{old: new}` or an even-length list `["old1", "new1", "old2", "new2"]`; odd-length list throws). Dot-separated paths are not supported.
- **Example**: `rename_keys({"title": "heading"})`

### `merge_keys(source_keys, target_key)`
- **Behavior**: Collects values from each key in `source_keys` on the root object (flattening arrays, skipping `null`), erases `source_keys`, and stores the combined array under `target_key` (if non-empty). `source_keys` must be top-level keys in the object (dot-separated paths are not supported).
- **Example**: `merge_keys(["primary_tags", "extra_tags"], "all_tags")`

### `sort_array(ascending=true)`
- **Behavior**: Recursively sorts JSON **array elements** using total JSON type ordering (`null < bool < number < string < array < object`). Object keys are already maintained in ascending alphabetical order by `jsoncons::json`.
- **Example**: `sort_array(ascending=true)`

### `deduplicate()`
- **Behavior**: Recursively removes duplicate elements from JSON arrays using canonical JSON serialization (`canonical_json_key`).
- **Example**: `deduplicate()`

### `jmespath(expr)` & `jsonpath(expr)`
- **Behavior**: Transforms the JSON document using a JMESPath expression or queries it using a JSONPath expression (`jsoncons`). Invalid expressions throw at runtime.
- **Example**: `jmespath("{title: title, count: length(tags)}")`

### `json_schema(schema, strict=true, error_key="_schema_errors")`
- **Behavior**: Validates against a JSON Schema (`schema` object or JSON string).
  - `strict=true`: throws `std::runtime_error` with all validation errors if invalid.
  - `strict=false`: leaves document intact and writes error strings array to `error_key` (if `error_key != ""` and root is an object).
- **Example**: `json_schema({type: "object", required: ["title"]})`

### `format_metadata(profile="common", source_key="meta", target_key="")`
- **Behavior**: Post-processes extracted metadata at `dict[source_key]` (default `"meta"`) into a normalized profile and writes to `dict[target_key]` (or overwrites `dict[source_key]` when `target_key == ""`).
  - `profile`: `"common"` (default), `"spec"`, `"ogp"`, `"dublin_core"`, `"citation"`, `"robots"`.
- **Example**: `format_metadata(profile="citation", source_key="meta", target_key="citation")`

### `json_parse(...)` / `json`
- **Signature**: `json_parse(objname="", allow_comments=false, allow_trailing_comma=false, allow_inf_and_nan=false, lossless_number=false, max_nesting_depth=1024, strict=true, lenient=false)`
- **Behavior**: Joins `values` with `\n`, clears `values`, parses JSON, and writes to `dict[objname]` (or merges into `dict` if `objname == ""`).
- **Caveats**:
  - `strict=false` suppresses parse exceptions (does nothing on invalid JSON).
  - `lenient=true` delegates to `digger::parse_object(..., true)` (ignoring `allow_comments`..`max_nesting_depth`), allowing unquoted keys, single quotes, `undefined`, and `+`-concatenated strings; invalid input returns `null` (skipped).
- **Example**: `$("script#cfg") { text | json("cfg", allow_comments=true) }`

### `json_dump(pretty=false, indent=2, source_key="")`
- **Behavior**: Serializes `dict` (or `dict[source_key]`) to a JSON string and replaces `values` with `[serialized]`.
- **Example**: `$("body") { json_dump(pretty=true, indent=2) -> "raw_json" }`

### `csv_parse(objname="", assume_header=true, delimiter=",", trim=true, strict=true)` & `csv_dump(assume_header=true, delimiter=",", trim=true, source_key="")`
- **Behavior**: Decodes CSV in `values` into `dict` (array of objects if `assume_header=true`, array of arrays if `false`) or encodes `dict`/`dict[source_key]` into CSV in `values`.
- **Example**: `$("pre.csv") { text | csv_parse("rows", delimiter=";") }`

---

## XPath, Tables, Metadata, Dates, Unicode & Fuzzy Matching

| Step | Parameters & Defaults | Mutates | Notes |
| --- | --- | --- | --- |
| `xpath` | `(expr, attr="")` | Appends to `values` | `libxml2` XPath 1.0 |
| `xpath3` | `(expr, attr="")` | Appends to `values` | `lxml2-query` XPath 3.1 (when `XSEL_USE_XPATH3=ON`) |
| `table` | `(key="", header=true, normalize_headers=false, trim_cells=true)` | `values` (or `dict[key]` + clears `values`) | `colspan` up to 64 |
| `dl` | `(key="", normalize_keys=false, trim_values=true, collapse_single=true)` | `values` (or `dict[key]` + clears `values`) | `<dl>/<dt>/<dd>` key-value extraction |
| `forms` | `(key="", include_hidden=true, include_options=true, base_url="")` | `values` (or `dict[key]` + clears `values`) | `<form>` action, method & fields |
| `microdata` | `(key="", resolve_urls=false, base_url="", format="raw")` | `values` (or `dict[key]` + clears `values`) | HTML5 `itemscope`/`itemprop` + `itemref` (`raw`/`spec`/`common`) |
| `extract_links` | `(key="", base_url="", unique=true, include_rel_links=true, format="raw")` | `values` (or `dict[key]` + clears `values`) | `<a>` links + `pagination` + `discovery` (`raw`/`spec`/`common`) |
| `extract_media` | `(key="", base_url="", parse_srcset=true)` | `values` (or `dict[key]` + clears `values`) | `<img>`/`<source>`/`<video>`/`<audio>` + `srcset` |
| `readability` | `(key="", include_html=false, include_headings=true, min_text_len=25)` | `values` (or `dict[key]` + clears `values`) | Main article text, title, excerpt & headings |
| `extract_meta` | `(key="meta", include_json_ld=true, index_json_ld=false, format="raw", resolve_urls=false, base_url="")` | Writes to `dict` | `<title>`, `<meta>`, OGP, DC, citations, JSON-LD (`raw`/`spec`/`common`) |
| `rdfa` | `(key="", resolve_urls=false, base_url="", format="spec")` | `values` (or `dict[key]` + clears `values`) | W3C RDFa 1.1 Core/Lite (`spec`/`common`) |
| `microformats` | `(key="", base_url="", format="spec")` | `values` (or `dict[key]` + clears `values`) | Microformats2 `h-*` + `rels` (`spec`/`common`) |
| `coins` | `(key="", format="spec")` | `values` (or `dict[key]` + clears `values`) | OpenURL COinS Z39.88 KEV (`spec`/`common`) |
| `parse_date` | `(fmt="", output="iso", key="", tz="UTC", now="")` | `values` (or `dict[key]` + clears `values`) | `absl::Time` + relative dates |
| `unicode_normalize` | `(form="NFC")` | `values` | `NFC`, `NFD`, `NFKC`, `NFKD` |
| `strip_accents` | `()` | `values` | Strips combining marks (`Mn`) |
| `fuzzy_filter` | `(query, threshold=0.8, algo="jaro_winkler", case_sensitive=false, sort_by_score=false)` | Filters `values` | `jaro_winkler` (`jw`), `levenshtein` (`lev`, `edit`) |
| `similarity` | `(query, algo="jaro_winkler", case_sensitive=false, key="")` | `values` (or `dict[key]` + clears `values`) | Scores in `[0.0, 1.0]` |
| `format_phone` | `(default_country="US", style="e164", drop_invalid=true)` | `values` | Normalizes phone numbers (`XSEL_USE_PHONE`) |
| `extract_phones` | `(default_country="US", style="e164", deduplicate=true)` | `values` | Extracts & formats all phones from text (`XSEL_USE_PHONE`) |

### `xpath(expr, attr="")`
- **Behavior**: Evaluates XPath 1.0 `expr` with `ctx->node` set to the current `Node`.
  - Nodeset: extracts `attr` (if non-empty, on element nodes) or `xmlNodeGetContent`.
  - String / Number / Boolean: appends the scalar stringified result.
- **Caveat**: Invalid XPath syntax throws `std::runtime_error`.
- **Example**: `$("div.post") { xpath(".//a/@href") -> "links" }`

### `xpath3(expr, attr="")`
- **Behavior**: Compiles and evaluates an XPath 3.1 `expr` via `lxml2-query` (`XPathParser::Create` / `node.EvaluateXPath`) relative to the current `Node` (available when built with `-DXSEL_USE_XPATH3=ON`, enabled by default).
  - Nodes: extracts `attr` (if non-empty, on element nodes) or `stringValue()`.
  - Atomic items: appends `asString()`.
  - Arrays: recursively flattens array members and appends their extracted values.
- **Caveats**:
  - Invalid XPath 3.1 syntax throws at parse/construction time.
  - Map or function items throw `lxml2::XPathTypeException` (`FOTY0014`).
  - No-op if `expr` is `""` or `node` is invalid.
- **Example**: `$("div.post") { xpath3("string-join(.//a/@href, ', ')") -> "links_csv" }`

### `table(key="", header=true, normalize_headers=false, trim_cells=true)`
- **Behavior**: Extracts the current `<table>` (or first descendant `<table>`) into a JSON array of row objects (`header=true`, deduplicating header names with `_2`, `_3`, ... and `col_N` for empty headers) or row arrays (`header=false`). Supports `colspan` (up to 64; spanned cells get `""`).
  - `normalize_headers=true`: lowercases and replaces non-alphanumeric runs with `_`.
  - If `key != ""`: writes native JSON array to `dict[key]` and **clears `values`**.
  - If `key == ""`: pushes serialized JSON string into `values`.
- **Example**: `$("table.specs") { table(key="specs", normalize_headers=true) }`

### `dl(key="", normalize_keys=false, trim_values=true, collapse_single=true)`
- **Behavior**: Extracts the current `<dl>` (or first descendant `<dl>`, including HTML5 `<div>`-wrapped groups) into a JSON object mapping `<dt>` terms to `<dd>` definitions.
  - Duplicate `<dt>` keys are deduplicated with `_2`, `_3`, ...; `normalize_keys=true` lowercases and replaces non-alphanumeric runs with `_`.
  - `collapse_single=true`: a single `<dd>` becomes a string, multiple `<dd>`s become a JSON array, and 0 `<dd>`s become `""`. When `collapse_single=false`, every term maps to a JSON array.
  - If `key != ""`: writes native JSON object to `dict[key]` and **clears `values`**.
  - If `key == ""`: pushes serialized JSON string into `values`.
- **Example**: `$("dl.specs") { dl(key="specs", normalize_keys=true) }`

### `forms(key="", include_hidden=true, include_options=true, base_url="")`
- **Behavior**: Extracts the current `<form>` (as a 1-element array) or all descendant `<form>` elements into a JSON array of form objects (`id`, `name`, `action`, `method` defaulting to `"GET"`, `enctype`, and `fields`).
  - `fields` includes `<input>`, `<textarea>`, `<select>`, and `<button>` controls in DOM order (skipping nested `<form>`s).
  - `include_hidden=false` skips `<input type="hidden">`; `include_options=true` includes `<select>` `<option>` lists (`value`, `text`, `selected`).
  - If `base_url != ""`, resolves relative `action` URLs via `xmlBuildURI`.
  - If `key != ""`: writes native JSON array to `dict[key]` and **clears `values`**.
  - If `key == ""`: pushes serialized JSON string into `values`.
- **Example**: `$("body") { forms(key="forms", base_url="https://example.com") }`

### `microdata(key="", resolve_urls=false, base_url="", format="raw")`
- **Behavior**: Extracts top-level `[itemscope]` items into a JSON array of objects (`@type`, `@id`, and `itemprop` fields), recursively nesting child `itemscope` properties, smart-collapsing repeated `itemprop` values into arrays, and resolving `itemref` IDs across the document.
  - Evaluates property values per the HTML5 Microdata spec (`content` on `<meta>`, `src` on media elements, `href` on `<a>`/`<link>`, `data` on `<object>`, `value` on `<data>`/`<meter>`, `datetime` on `<time>`, otherwise trimmed text).
  - `resolve_urls=true` resolves URLs against `base_url`.
  - `format`: `"raw"` (default), `"spec"` (W3C Microdata JSON `{"items": [{"type", "id", "properties"}]}`), or `"common"` (simplified objects).
  - If `key != ""`: writes native JSON to `dict[key]` and **clears `values`**.
  - If `key == ""`: pushes serialized JSON string into `values`.
- **Example**: `$("body") { microdata(key="microdata", resolve_urls=true, base_url="https://shop.example.com", format="spec") }`

### `extract_links(key="", base_url="", unique=true, include_rel_links=true, format="raw")`
- **Behavior**: Extracts `<a href>` elements into `{ links: [...], pagination: { ... } }` (each link has `href`, `text`, and optional `rel`, `title`, `target`).
  - `pagination` collects `next`, `prev`, `first`, `last`, `canonical`, and `alternate` from `<a>` and (when `include_rel_links=true`) `<link rel>` tags.
  - `format`: `"raw"` (default), or `"spec"` / `"common"` (adds `discovery` with `feeds`, `oembed`, `webmention`, `manifest`, `opensearch`, and structured IANA link relations).
  - Resolves URLs against `base_url` if non-empty; deduplicates `links` by resolved `href` when `unique=true`.
  - If `key != ""`: writes native JSON object to `dict[key]` and **clears `values`**.
  - If `key == ""`: pushes serialized JSON string into `values`.
- **Example**: `$("html") { extract_links(key="links_info", base_url="https://example.com", format="spec") }`

### `extract_media(key="", base_url="", parse_srcset=true)`
- **Behavior**: Extracts `<img>`, `<source>`, `<video>`, and `<audio>` elements into a JSON array of media objects (`tag`, `src`, `alt`, `width`, `height`, `type`, `media`, `poster`, `controls`, `srcset`).
  - When `parse_srcset=true`, parses `srcset` attributes into `[{ url, weight }]` arrays (resolving URLs against `base_url` if non-empty).
  - If `key != ""`: writes native JSON array to `dict[key]` and **clears `values`**.
  - If `key == ""`: pushes serialized JSON string into `values`.
- **Example**: `$("body") { extract_media(key="media", base_url="https://cdn.example.com") }`

### `readability(key="", include_html=false, include_headings=true, min_text_len=25)`
- **Behavior**: Scores candidate containers (`<article>`, `<main>`, `<section>`, `<div>`) while filtering out boilerplate (`<nav>`, `<footer>`, `<aside>`, `<form>`, `<script>`, `<style>`, and sidebar/cookie/banner/comment/promo/menu classes) and extracts `{ title, text, excerpt, word_count, char_count }` (plus `headings: [{ level, text }]` when `include_headings=true` and `html` when `include_html=true`).
  - If `key != ""`: writes native JSON object to `dict[key]` and **clears `values`**.
  - If `key == ""`: pushes serialized JSON string into `values`.
- **Example**: `$("html") { readability(key="article", include_headings=true) }`

### `extract_meta(key="meta", include_json_ld=true, index_json_ld=false, format="raw", resolve_urls=false, base_url="")`
- **Behavior**: Searches the current node for `<title>`, `<link rel="canonical" href="...">`, `<meta name|property|http-equiv="..." content="...">` (first occurrence wins per key), and `<script type="application/ld+json">` (parsed into `json_ld` array; malformed JSON-LD blocks are skipped silently).
  - `index_json_ld` (`bool`, default `false`): When `true` (and `include_json_ld=true`), recursively indexes JSON-LD objects and `@graph` entries by `@type` under `json_ld_by_type` (a single object for one match, or an array for multiple).
  - `format`: `"raw"` (default), `"spec"` (structured `open_graph`, `twitter`, `dublin_core`, `citation`, `robots`, `geo`, `security`, `monetization`), or `"common"` (normalized summary object).
  - `resolve_urls=true` resolves relative URLs against `base_url`.
  - Writes into `dict[key]` (or directly into `dict` root if `key == ""`).
- **Example**: `Scraper().extract_meta(format="spec", resolve_urls=true, base_url="https://example.com")`

### `rdfa(key="", resolve_urls=false, base_url="", format="spec")`
- **Behavior**: Extracts W3C RDFa 1.1 Core & Lite structured data (`vocab`, `prefix`, `typeof`, `property`, `resource`, `about`, `content`, `datatype`, `rel`, `rev`).
  - `format`: `"spec"` (default, JSON-LD-compatible graph nodes with `@id`, `@type`, expanded IRIs, and typed literals) or `"common"` (compact objects with short property/type names).
  - `resolve_urls=true` resolves URLs against `base_url`.
  - If `key != ""`: writes native JSON to `dict[key]` and **clears `values`**.
- **Example**: `$("body") { rdfa(key="rdfa", resolve_urls=true, base_url="https://example.com", format="common") }`

### `microformats(key="", base_url="", format="spec")`
- **Behavior**: Extracts Microformats2 (`h-*`, `p-*`, `u-*`, `dt-*`, `e-*`, `value-class-pattern`) and document `rels` / `rel-urls`.
  - `format`: `"spec"` (default, canonical `mf2json` `{"items", "rels", "rel-urls"}`) or `"common"` (unwraps single-element property arrays).
  - If `key != ""`: writes native JSON to `dict[key]` and **clears `values`**.
- **Example**: `$("body") { microformats(key="mf2", base_url="https://example.com", format="spec") }`

### `coins(key="", format="spec")`
- **Behavior**: Parses ANSI/NISO Z39.88-2004 (R2010) OpenURL COinS KEV payloads from `<span class="Z3988" title="...">` elements.
  - `format`: `"spec"` (default, ContextObject JSON with `ctx_ver`, `rft_val_fmt`, `rfr_id`, `rft_id`, `rft`) or `"common"` (normalized bibliographic citation objects).
  - If `key != ""`: writes native JSON to `dict[key]` and **clears `values`**.
- **Example**: `$("body") { coins(key="coins", format="common") }`

### `parse_date(fmt="", output="iso", key="", tz="UTC", now="")`
- **Behavior**: Parses each trimmed non-empty string in `values` via `absl::Time` (using `fmt` if provided, or auto-detecting 15 common ISO/RFC/slash/month-name formats). When `fmt == ""` and auto-formats fail, falls back to relative expressions (`"just now"`, `"now"`, `"today"`, `"yesterday"`, `"tomorrow"`, `"last/next <unit>"`, `"<N|a|an> <unit> ago"`, `"in <N|a|an> <unit>"`). Unparseable strings are dropped.
  - `output`: `"iso"` (`%Y-%m-%dT%H:%M:%SZ` for UTC, `%Y-%m-%dT%H:%M:%S%Ez` otherwise), `"date"` (`%Y-%m-%d`), `"unix"` (integer seconds), `"unix_ms"` (integer milliseconds), or any custom `absl::FormatTime` format string.
  - `now` (`string`, default `""`): Optional anchor timestamp (auto-parsed in `tz`) used for relative expressions instead of `absl::Now()`.
  - If `key == ""`: replaces `values` with formatted strings.
  - If `key != ""`: writes native ints/strings to `dict[key]` (when at least one date parsed) and **clears `values`**.
- **Caveat**: Unknown `tz` or invalid `now` throws `std::invalid_argument`.
- **Example**: `$("time") { text | parse_date(output="date", now="2026-11-20T12:00:00Z", key="posted_date") }`

### `unicode_normalize(form="NFC")` & `strip_accents()`
- **Behavior**:
  - `unicode_normalize`: Normalizes UTF-8 strings in `values` to `NFC`, `NFD`, `NFKC`, or `NFKD` (case-insensitive). Unknown form throws.
  - `strip_accents`: Decomposes and strips combining marks (`UTF8PROC_DECOMPOSE | UTF8PROC_STRIPMARK`) — e.g. `"Café"` → `"Cafe"`.
- **Example**: `$("h1") { text | unicode_normalize("NFKC") | strip_accents -> "ascii_title" }`

### `fuzzy_filter(query, threshold=0.8, algo="jaro_winkler", case_sensitive=false, sort_by_score=false)` & `similarity(query, algo="jaro_winkler", case_sensitive=false, key="")`
- **Behavior**:
  - `algo`: `"jaro_winkler"` (`"jw"`) or `"levenshtein"` (`"lev"`, `"edit"`). Unknown algo throws.
  - `fuzzy_filter`: Retains items in `values` with similarity `>= threshold`, optionally sorted descending by score (`sort_by_score=true`).
  - `similarity`: If `key == ""`, replaces `values` with score strings (`[0.0, 1.0]`); if `key != ""`, writes native `double`s to `dict[key]` and **clears `values`**.
- **Caveat**: `case_sensitive=false` performs ASCII `A-Z` folding only.
- **Example**: `$("body") { find_all("li", Text) | fuzzy_filter("Mechanical Keyboard", threshold=0.75, sort_by_score=true) -> "matches" }`

### `format_phone(default_country="US", style="e164", drop_invalid=true)` & `extract_phones(default_country="US", style="e164", deduplicate=true)`
- **Behavior**: Available when built with `-DXSEL_USE_PHONE=ON` (default; uses built-in light RE2 engine or Google `libphonenumber` when `-DXSEL_USE_LIBPHONENUMBER=ON`).
  - `default_country`: ISO 3166-1 alpha-2 region code (e.g. `"US"`, `"BR"`, `"GB"`) used for numbers without an international `+` prefix.
  - `style`: `"e164"` (default), `"international"`, `"national"`, or `"digits"`.
  - `format_phone`: Formats each string in `values`. Invalid numbers are dropped when `drop_invalid=true`, or kept verbatim when `drop_invalid=false`.
  - `extract_phones`: Scans each string in `values` for phone numbers, formats every match, and replaces `values` with the extracted list (deduplicated preserving order when `deduplicate=true`).
- **Example**: `$(".contact") { text | extract_phones(default_country="US", style="e164") -> "phones" }`

---

## Embedded QuickJS Execution, Mocking & Debugging

Available when built with `-DXSEL_USE_QUICKJS=ON` (enabled by default). Runs inside a per-document sandboxed QuickJS session with DOM mutation support, browser shims, and offline mocking.

| Step | Parameters & Defaults | Mutates | Notes |
| --- | --- | --- | --- |
| `exec_scripts` | `(selector="script", ignore_errors=false)` | DOM + JS session | Executes inline `<script>` elements (or `values` if `selector=""`) and flushes queued `DOMContentLoaded`/`load`/timer/microtask callbacks |
| `eval_js` | `(code, key="")` | `dict[key]` or `values` | Evaluates JS `code` with `node`, `document`, `values`, and `dict` in scope |
| `js_mock` | `(path, value)` | JS session | Sets a JSON `value` at a dotted JS `path` (e.g. `"window.config.tier"`) |
| `js_mock_fn` | `(path, code)` | JS session | Installs a JS function defined by `code` at dotted `path` |
| `js_mock_fetch` | `(pattern, status=200, body="")` | JS session | Registers an offline `fetch()` mock matching URL `pattern` |
| `js_spy` | `(path)` | JS session | Installs a call spy on dotted JS `path` |
| `js_debug` | `(key="")` | `dict[key]` or `values` | Emits the session's JSON debug report (calls, DOM mutations, missing accesses, console) |

### `exec_scripts(selector="script", ignore_errors=false)` & `eval_js(code, key="")`
- **Behavior**: `exec_scripts` runs matching inline `<script>` tags (or `values` when `selector == ""`) against the document's live DOM tree, updating `js_scripts_executed` and `js_dom_mutations` metrics. `eval_js` evaluates `code` with `node`, `document`, `values`, and `dict` bound; non-`undefined` return values are written to `dict[key]` (or replace `values` when `key == ""`).
- **Example**:
  ```xsel2
  page = Scraper()
    | $("html") {
        js_mock_fetch("/api/price", 200, "{\"price\": 49.99}")
        | exec_scripts("script")
        | eval_js("document.querySelector('.price')?.textContent", key="price")
      }
  ```

---

## Debugging

| Step | Parameters & Defaults | Mutates | Notes |
| --- | --- | --- | --- |
| `debug` | `(prefix="DEBUG: ", print_dict=false, print_node=false)` | None (prints to `stderr`) | Inspects live pipeline state |

### `debug(prefix="DEBUG: ", print_dict=false, print_node=false)`
- **Behavior**: Prints `values` (with indices and quoted strings), and optionally `dict` (`print_dict=true`) and `node.Text()` / `node.OwnText()` (`print_node=true`) to `stderr`. Does not modify `values` or `dict`.
- **Example**: `$(".price") { text | debug("raw_price", print_dict=true) | trim -> "price" }`

---

## Control Flow, Branching, Slots & Composition

| Construct / Step | Syntax / Parameters | Aliases | Scope / Behavior |
| --- | --- | --- | --- |
| `save` / `restore` | `save(name)` / `restore(name)` | — | Save/recall `values` in per-node `ExecutionContext` slots |
| `tee` | `tee { ... }` | `branch` | Runs block on a copy of `values`, sharing `dict` |
| `each` | `each(selector, key="") { ... }` | — | Relative nested sub-extractor on current `Node` |
| `when_exists` / `unless_exists` | `when_exists(selector) { ... }` / `unless_exists(selector) { ... }` | — | Conditional block on CSS selector match inside current `Node` |
| `when_match` | `when_match(pattern, negate=false, flags=null) { ... }` | — | Conditional block if any item in `values` matches RE2 `pattern` |
| `skip_if_exists` | `skip_if_exists(selector)` | — | Drops current item before merge if `selector` matches inside `Node` |
| `skip_if_empty` | `skip_if_empty()` | — | Drops current item before merge if `values` has no non-whitespace items |
| `abort_if_exists` | `abort_if_exists(selector, key="", reason="")` | — | Optionally sets `dict[key]`, then aborts remaining extractors |
| `finalize` | `finalize { ... }` | — | Scraper-level post-processing block (always runs once at end) |
| `pipe` / `use` | `pipe name = { ... }` / `use(name)` | — | Defines and splices reusable step sequences |
| `include` | `include(scraper_name)` | — | Appends extractors and `finalize` steps from another scraper |

### `save(name)` & `restore(name)`
- **Behavior**: `save(name)` snapshots `values` into `ctx.slots[name]` for the current node; `restore(name)` restores `values` from `ctx.slots[name]` (or clears `values` if `name` was never saved).
- **Caveats**:
  - Slots belong to the current `Extractor` match's `ExecutionContext`; they are shared with nested `tee`, `when_*`, and `unless_exists` blocks on the same node, but **not** across different matched nodes or `each(...)` sub-extractors.
  - Calling `SaveValuesStep` directly in C++ without an `ExecutionContext` throws `std::runtime_error`.
- **Example**: `$("a.profile") { text | squish | save("label") | @href -> "url" | restore("label") -> "name" }`

### `tee { ... }` / `branch { ... }`
- **Behavior**: Clones `values` into `local_values` and executes the steps inside `{ ... }` against `(node, local_values, dict, ctx)`. Dict/JSON transforms inside `tee` run immediately against `dict`. When the block exits, outer `values` remains unmodified.
- **Caveats**: Shares `dict` and `ctx` (`save`/`restore`, `skip_item`, `abort_scraper`) with the outer node pass.
- **Example**: `$("a.item") { @href | tee { url_part("host") -> "domain" } | strip_query -> "url" }`

### `each(selector, key="") { ... }`
- **Parameters**:
  - `selector` (`string`, required): CSS selector evaluated relative to the current `Node` (pass `""` to target the current `Node` itself).
  - `key` (`string`, default `""`): Optional dot-path in `dict` under which matched sub-items are merged.
- **Behavior**: Runs a nested `Extractor` inside the current `Node`, supporting arbitrary nesting, overlapping-key array grouping, and `@key` / `@value` collapsing. (Writing `select(sel, key) { ... }` or `$(sel, key) { ... }` directly inside `{ ... }` is syntactic sugar for `each(sel, key) { ... }`.)
- **Caveats**: Does not read or modify the outer `values` vector. If `abort_if_exists` triggers inside `each`, `ctx.abort_scraper` propagates to abort the outer scraper too.
- **Example**:
  ```xsel2
  $("div.product") {
    each("ul.specs li", "specs") {
      find(".k") -> "@key"
      | find(".v") -> "@value"
    }
  }
  ```

### `when_exists(selector) { ... }`, `unless_exists(selector) { ... }` & `when_match(pattern, negate=false, flags=null) { ... }`
- **Behavior**:
  - `when_exists(selector)` / `unless_exists(selector)`: Runs `{ ... }` on the shared `(node, values, dict, ctx)` if `selector` matches (or does not match, for `unless_exists`) any node inside the current `Node`.
  - `when_match(pattern, negate=false, flags=null)`: Runs `{ ... }` if any string in `values` matches RE2 `pattern` (`RE2::PartialMatch`; inverted when `negate=true`). Uses the same RE2 `flags` rules as [Regex, Aho-Corasick & Filtering](#regex-aho-corasick--filtering) (`null`/`""` = **case-sensitive**).
- **Caveats**: Dict/JSON transforms placed inside these blocks execute immediately on `dict` when the condition passes.
- **Example**: `$(".price") { text | when_match("free", negate=true) { to_number(key="price") } }`

### `skip_if_exists(selector)`, `skip_if_empty()` & `abort_if_exists(selector, key="", reason="")`
- **Behavior**:
  - `skip_if_exists(selector)`: Sets `ctx.skip_item = true` if `selector` matches inside the current `Node`, discarding the current item before merging into `dest`.
  - `skip_if_empty()`: Sets `ctx.skip_item = true` if `values` contains no non-whitespace strings.
  - `abort_if_exists(selector, key="", reason="")`: If `selector` matches inside the current `Node`, optionally writes `reason` (or `true` when `reason == ""`) to `dict[key]` (using `Overwrite`, `nested_path=true`) if `key != ""`, sets `ctx.abort_scraper = true` (leaving the current item to merge), and stops all remaining extractors.
- **Caveats**: Even when `abort_if_exists` fires, `finalize { ... }` still executes afterwards.
- **Example**:
  ```xsel2
  page = Scraper()
    | $("html") { abort_if_exists(".geo-blocked", key="blocked_reason", reason="geo") }
    | $("div.card", "cards") { skip_if_exists(".ad-banner") | find("h2") -> "title" }
  ```

### `finalize { ... }`
- **Behavior**: Attaches post-processing steps to the scraper that execute **once** after all extractors finish (and after the first `preprocess_key_value` pass), even if preceding extractors matched 0 nodes or `abort_if_exists` aborted early. Every step inside `finalize` (including dict/JSON transforms) runs immediately with `root_node`, an empty `values` vector, and `dest` as `dict`. Top-level dict/JSON transforms placed outside `{ ... }` blocks execute in this same pass. Runs `preprocess_key_value` again upon completion.
- **Example**:
  ```xsel2
  product = Scraper()
    | $("h1") { text | clean -> "title" }
    | finalize { coalesce_keys({"heading": ["og_title", "title"]}) | omit_keys(["_tmp"]) }
  ```

### `pipe <name> = { ... }` / `use(name)` & `include(scraper_name)`
- **Behavior**:
  - `pipe <name> = { ... }` (top-level declaration; `=`, `:`, `:=`, or space accepted before `{`): Compiles a reusable step sequence. `use(<name>)` splices those steps into the current chain at parse time (unknown `<name>` throws).
  - `include(<scraper_name>)`: Appends all extractors and `finalize` steps from a previously declared scraper into the current scraper (unknown `<scraper_name>` throws).
- **Example**:
  ```xsel2
  pipe link_kv = { text | squish -> "@key" | @href | squish -> "@value" };
  base = Scraper().select("head") { extract_meta("meta") };
  full = Scraper().include(base).select(".social a", "social") { use(link_kv) };
  ```

---

## Limitations

- **Regex (`regex_*`, `when_match`)**: Powered by `re2`—linear-time, but no lookahead, lookbehind, or backreferences. Default is case-sensitive unless `flags="icase"` / `"i"` is passed.
- **JS Digger (`js_block`, `js_blocks`, `parse_js`)**: Heuristic literal extraction without a JS runtime (`MAX_PARSE_DEPTH = 512`). Dynamic expressions or non-literal JS constructs cannot be evaluated (use `exec_scripts` / `eval_js` when built with `-DXSEL_USE_QUICKJS=ON`).
- **QuickJS (`exec_scripts`, `eval_js`, `js_mock*`, `js_spy`, `js_debug`)**: Requires `-DXSEL_USE_QUICKJS=ON` (default); runs offline without live network access (`fetch` is mocked via `js_mock_fetch`).
- **XPath (`xpath`, `xpath3`)**: `xpath3` requires `-DXSEL_USE_XPATH3=ON` (default).
- **Fuzzy (`fuzzy_filter`, `similarity`)**: `case_sensitive=false` folds ASCII `A-Z` only (not full Unicode case folding).
- **Save/Restore (`save`, `restore`)**: Calling `SaveValuesStep` in C++ without an `ExecutionContext` throws `std::runtime_error`; slots do not cross node or `each(...)` boundaries.

---

## Degradation Detection

Each step family updates corresponding `ExtractionMetrics` counters so you can pinpoint where a pipeline degraded:

| Step Family | Counters / Signals |
| --- | --- |
| **CSS (`select`, `find`, `find_all`)** | `selector_attempts`, `selector_misses` |
| **XPath (`xpath`, `xpath3`)** | `xpath_attempts`, `xpath_misses`, `xpath_errors` |
| **JS Digger (`js_block`, `js_blocks`, `parse_js`)** | `bytes_scanned`, `js_block_prefix_misses`, `js_block_unbalanced`, `js_block_limit_exceeded`, `parse_js_empty`, `parse_js_partial`, `parse_js_depth_overflows`, `parse_js_limit_exceeded` (plus `--strict-js` / `strict=true`) |
| **QuickJS (`exec_scripts`, `eval_js`)** | `js_eval_attempts`, `js_eval_errors`, `js_scripts_executed`, `js_dom_mutations`, plus `js_debug()` / `--js-debug` |
| **JSON / CSV / Structured** | `json_parse_failures`, `csv_parse_failures`, `structured_parse_failures` |
| **Dict & Pipeline** | `dict_key_misses`, `step_errors`, plus `debug(label)` and `abort_if_exists` / `skip_if_empty` |
