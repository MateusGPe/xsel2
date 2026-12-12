# ── Project Options ──────────────────────────────────────────────────────────
option(XSEL_BUILD_WASM "Build xsel2 WebAssembly module" OFF)
option(XSEL_USE_BROWSER_DOM "Use host browser DOM and JS engine instead of lxml2-query/QuickJS (requires EMSCRIPTEN)" OFF)
option(XSEL_USE_WARC "Build WARC archive support (requires zlib)" ON)
option(XSEL_ENABLE_DEBUG_TRACE "Build packages/xsel_debug sub-pack for DSL/step execution debugging" OFF)
option(XSEL_SUPPRESS_THIRD_PARTY_WARNINGS "Suppress compiler warnings when building third-party dependencies" OFF)

set(LXML2_QUERY_BACKEND "LIBXML2" CACHE STRING "DOM parser backend for lxml2-query: LIBXML2, LEXBOR, or BROWSER")
set_property(CACHE LXML2_QUERY_BACKEND PROPERTY STRINGS LIBXML2 LEXBOR BROWSER)
string(TOUPPER "${LXML2_QUERY_BACKEND}" LXML2_QUERY_BACKEND)
if(NOT LXML2_QUERY_BACKEND STREQUAL "LIBXML2" AND NOT LXML2_QUERY_BACKEND STREQUAL "LEXBOR" AND NOT LXML2_QUERY_BACKEND STREQUAL "BROWSER")
  message(FATAL_ERROR "Invalid LXML2_QUERY_BACKEND='${LXML2_QUERY_BACKEND}'. Expected LIBXML2, LEXBOR, or BROWSER.")
endif()

option(XSEL_USE_XPATH3 "Enable XPath3Step using lxml2-query XPath 3.1 engine" ON)
option(XSEL_USE_QUICKJS "Enable embedded QuickJS runtime for DOM-aware JS execution" ON)
option(XSEL_USE_AES "Enable decrypt_aes128 step using header-only AES-128-CBC" ON)
option(XSEL_USE_EIDOS "Enable Eidos deterministic template induction, extraction, and distillation steps" ON)
option(XSEL_USE_PHONE "Enable format_phone and extract_phones steps" ON)
option(XSEL_USE_LIBPHONENUMBER "Use Google libphonenumber instead of built-in light phone engine" OFF)

set(XSEL_FETCH_LIBPHONENUMBER "AUTO" CACHE STRING
  "Whether to fetch libphonenumber from source: AUTO (fallback if not found), ON (always fetch), OFF (require system)")
set_property(CACHE XSEL_FETCH_LIBPHONENUMBER PROPERTY STRINGS AUTO ON OFF)

# Silence CMake < 3.10 deprecation warnings in third-party dependencies (e.g. jsoncons) on CMake 4+
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.0" AND NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
endif()

# Silence pybind11 FindPython compatibility mode warning
if(NOT DEFINED PYBIND11_FINDPYTHON OR PYBIND11_FINDPYTHON STREQUAL "COMPAT")
  set(PYBIND11_FINDPYTHON NEW CACHE STRING "Use FindPython for pybind11" FORCE)
endif()

if(EMSCRIPTEN)
  set(XSEL_BUILD_WASM ON)
  set(XSEL_USE_WARC OFF CACHE BOOL "Build WARC archive support (requires zlib)" FORCE)
  if(XSEL_USE_BROWSER_DOM)
    set(LXML2_QUERY_BACKEND "BROWSER" CACHE STRING "DOM parser backend for lxml2-query: LIBXML2, LEXBOR, or BROWSER" FORCE)
    set(LXML2_QUERY_BACKEND "BROWSER")
    set(XSEL_USE_QUICKJS OFF CACHE BOOL "Enable embedded QuickJS runtime for DOM-aware JS execution" FORCE)
    set(XSEL_USE_EIDOS OFF CACHE BOOL "Enable Eidos deterministic template induction, extraction, and distillation steps" FORCE)
  elseif(LXML2_QUERY_BACKEND STREQUAL "LIBXML2")
    set(XSEL_FETCH_LIBXML2 "ON" CACHE STRING
      "Whether to fetch libxml2 from source: AUTO (fallback if not found), ON (always fetch), OFF (require system)" FORCE)
  endif()
  add_compile_options(-fexceptions)
  add_link_options(-fexceptions)
elseif(XSEL_USE_BROWSER_DOM)
  message(FATAL_ERROR "XSEL_USE_BROWSER_DOM=ON requires Emscripten (EMSCRIPTEN).")
endif()

set(XSEL_FETCH_LIBXML2 "AUTO" CACHE STRING
  "Whether to fetch libxml2 from source: AUTO (fallback if not found), ON (always fetch), OFF (require system)")
set_property(CACHE XSEL_FETCH_LIBXML2 PROPERTY STRINGS AUTO ON OFF)
