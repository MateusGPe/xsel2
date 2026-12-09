cmake_minimum_required(VERSION 3.24)

project(
  xsel2
  VERSION 0.8.1
  DESCRIPTION "High-performance HTML/XML scraping, multi-pattern text search, and JSON transformation engine"
  LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)
include(cmake/CPM.cmake)

if(SKBUILD AND NOT DEFINED SCRAPERPY_VERSION_INFO AND DEFINED SKBUILD_PROJECT_VERSION)
  set(SCRAPERPY_VERSION_INFO "${SKBUILD_PROJECT_VERSION}")
endif()

if(DEFINED SCRAPERPY_VERSION_INFO)
  message(STATUS "Project version (from Python packaging): ${SCRAPERPY_VERSION_INFO}")
endif()

# ── Dependencies ─────────────────────────────────────────────────────────────
option(XSEL_BUILD_WASM "Build xsel2 WebAssembly module" OFF)
option(XSEL_USE_WARC "Build WARC archive support (requires zlib)" ON)
option(XSEL_ENABLE_DEBUG_TRACE "Build packages/xsel_debug sub-pack for DSL/step execution debugging" OFF)
option(XSEL_SUPPRESS_THIRD_PARTY_WARNINGS "Suppress compiler warnings when building third-party dependencies" OFF)
set(LXML2_QUERY_BACKEND "LIBXML2" CACHE STRING "DOM parser backend for lxml2-query: LIBXML2 or LEXBOR")
set_property(CACHE LXML2_QUERY_BACKEND PROPERTY STRINGS LIBXML2 LEXBOR)
string(TOUPPER "${LXML2_QUERY_BACKEND}" LXML2_QUERY_BACKEND)
if(NOT LXML2_QUERY_BACKEND STREQUAL "LIBXML2" AND NOT LXML2_QUERY_BACKEND STREQUAL "LEXBOR")
  message(FATAL_ERROR "Invalid LXML2_QUERY_BACKEND='${LXML2_QUERY_BACKEND}'. Expected LIBXML2 or LEXBOR.")
endif()
option(XSEL_USE_XPATH3 "Enable XPath3Step using lxml2-query XPath 3.1 engine" ON)
option(XSEL_USE_QUICKJS "Enable embedded QuickJS runtime for DOM-aware JS execution" ON)
option(XSEL_USE_AES "Enable decrypt_aes128 step using header-only AES-128-CBC" ON)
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
  if(LXML2_QUERY_BACKEND STREQUAL "LIBXML2")
    set(XSEL_FETCH_LIBXML2 "ON" CACHE STRING
      "Whether to fetch libxml2 from source: AUTO (fallback if not found), ON (always fetch), OFF (require system)" FORCE)
  endif()
  add_compile_options(-fexceptions)
  add_link_options(-fexceptions)
endif()

set(XSEL_FETCH_LIBXML2 "AUTO" CACHE STRING
  "Whether to fetch libxml2 from source: AUTO (fallback if not found), ON (always fetch), OFF (require system)")
set_property(CACHE XSEL_FETCH_LIBXML2 PROPERTY STRINGS AUTO ON OFF)

if(LXML2_QUERY_BACKEND STREQUAL "LIBXML2")
  if(XSEL_FETCH_LIBXML2 STREQUAL "OFF")
    find_package(LibXml2 REQUIRED)
  else()
    if(XSEL_FETCH_LIBXML2 STREQUAL "AUTO" AND NOT CPM_DOWNLOAD_ALL AND NOT CPM_DOWNLOAD_LibXml2)
      find_package(LibXml2 QUIET)
    endif()

    if(NOT LibXml2_FOUND)
      message(STATUS "xsel2: LibXml2 not found on system; fetching GNOME/libxml2 via CPM")
      CPMAddPackage(
        NAME LibXml2
        GITHUB_REPOSITORY GNOME/libxml2
        GIT_TAG v2.13.9
        GIT_SHALLOW TRUE
        SYSTEM ON
        OPTIONS
          "BUILD_SHARED_LIBS OFF"
          "LIBXML2_WITH_ICONV OFF"
          "LIBXML2_WITH_ICU OFF"
          "LIBXML2_WITH_LZMA OFF"
          "LIBXML2_WITH_ZLIB OFF"
          "LIBXML2_WITH_MODULES OFF"
          "LIBXML2_WITH_PYTHON OFF"
          "LIBXML2_WITH_PROGRAMS OFF"
          "LIBXML2_WITH_TESTS OFF")
    endif()
  endif()
endif()

CPMAddPackage(
  NAME jsoncons
  GITHUB_REPOSITORY danielaparker/jsoncons
  GIT_TAG v1.0.0
  GIT_SHALLOW TRUE
  SYSTEM ON
  OPTIONS
    "JSONCONS_BUILD_TESTS OFF")

if(NOT EMSCRIPTEN)
  find_package(pybind11 CONFIG QUIET)
  if(NOT pybind11_FOUND)
    CPMAddPackage(
      NAME pybind11
      GITHUB_REPOSITORY pybind/pybind11
      GIT_TAG stable
      GIT_SHALLOW TRUE
      SYSTEM ON)
  endif()
endif()

# Probe abslConfigVersion.cmake without loading abslTargets.cmake so an older
# distro Abseil (e.g. Ubuntu 24.04's 20220623) never pollutes absl::* targets
# before CPM falls back to lts_2026_08_17, while newer system Abseil (>= 20250127,
# e.g. 20260107 on vcpkg or 20260817 on Homebrew) is accepted without CMake's
# SameMajorVersion lock rejecting it.
function(_xsel_probe_absl_version config_version_file out_var)
  set(PACKAGE_FIND_VERSION "0")
  set(PACKAGE_FIND_VERSION_MAJOR "0")
  set(PACKAGE_FIND_VERSION_MINOR "0")
  set(PACKAGE_FIND_VERSION_PATCH "0")
  set(PACKAGE_FIND_VERSION_TWEAK "0")
  set(PACKAGE_FIND_VERSION_COUNT 0)
  include("${config_version_file}")
  set(${out_var} "${PACKAGE_VERSION}" PARENT_SCOPE)
endfunction()

if(NOT EMSCRIPTEN)
  set(_XSEL_ABSL_PROBE_SUFFIXES
    lib/cmake/absl
    lib64/cmake/absl
    share/absl
    share/cmake/absl)
  if(CMAKE_LIBRARY_ARCHITECTURE)
    list(PREPEND _XSEL_ABSL_PROBE_SUFFIXES "lib/${CMAKE_LIBRARY_ARCHITECTURE}/cmake/absl")
  endif()
  find_file(_XSEL_ABSL_CONFIG_VERSION
    NAMES abslConfigVersion.cmake absl-config-version.cmake
    PATHS ${absl_DIR}
    PATH_SUFFIXES ${_XSEL_ABSL_PROBE_SUFFIXES}
    NO_CACHE)
  if(_XSEL_ABSL_CONFIG_VERSION)
    _xsel_probe_absl_version("${_XSEL_ABSL_CONFIG_VERSION}" _XSEL_SYSTEM_ABSL_VERSION)
    if(_XSEL_SYSTEM_ABSL_VERSION AND _XSEL_SYSTEM_ABSL_VERSION VERSION_GREATER_EQUAL "20250127")
      find_package(absl CONFIG QUIET)
      if(absl_FOUND)
        message(STATUS "xsel2: Using system absl ${absl_VERSION} (${absl_DIR})")
      endif()
    else()
      message(STATUS "xsel2: System absl '${_XSEL_SYSTEM_ABSL_VERSION}' at ${_XSEL_ABSL_CONFIG_VERSION} is < 20250127; falling back to CPM")
    endif()
  endif()
endif()
if(NOT absl_FOUND)
  message(STATUS "xsel2: Using CPM absl (lts_2026_08_17)")
  # Mark absl as SYSTEM so -Wall/-Wextra/-Wpedantic on xsel2 targets do not emit
  # warnings from absl headers. System/vcpkg/Homebrew deps (e.g. libphonenumber)
  # are IMPORTED (implicitly SYSTEM) and linked after absl::* on scraper so
  # _deps/absl-src precedes /usr/local/include or /opt/homebrew/include.
  CPMAddPackage(
    NAME absl
    GITHUB_REPOSITORY abseil/abseil-cpp
    GIT_TAG lts_2026_08_17
    GIT_SHALLOW TRUE
    SYSTEM ON
    OPTIONS
      "ABSL_PROPAGATE_CXX_STD ON"
      "ABSL_BUILD_TESTING OFF"
      "ABSL_BUILD_TEST_HELPERS OFF"
      "ABSL_ENABLE_INSTALL OFF")
endif()
if(MINGW AND TARGET absl_time_zone)
  # Abseil lts_2026_08_17 (20260817.0, latest LTS) guards Windows fopen_s with
  # _MSC_VER rather than _WIN32, so MinGW takes the POSIX open(..., O_NONBLOCK)
  # path where O_NONBLOCK is undefined. Fixed upstream on abseil-cpp master via
  # `#ifndef O_NONBLOCK`; drop this workaround when upgrading past lts_2026_08_17.
  target_compile_definitions(absl_time_zone PRIVATE O_NONBLOCK=0)
endif()

CPMAddPackage(
  NAME re2
  GITHUB_REPOSITORY google/re2
  GIT_TAG 2025-11-05
  GIT_SHALLOW TRUE
  SYSTEM ON
  OPTIONS
    "RE2_BUILD_TESTING OFF"
    "RE2_INSTALL OFF")

CPMAddPackage(
  NAME utf8proc
  GITHUB_REPOSITORY JuliaStrings/utf8proc
  GIT_TAG v2.12.0
  GIT_SHALLOW TRUE
  SYSTEM ON
  OPTIONS
    "BUILD_SHARED_LIBS OFF"
    "UTF8PROC_ENABLE_TESTING OFF")

CPMAddPackage(
  NAME lxml2_query
  GITHUB_REPOSITORY MateusGPe/lxml2-query-v1
  GIT_TAG lexbor
  GIT_SHALLOW TRUE
  SYSTEM ON
  OPTIONS
    "LXML2_QUERY_BACKEND ${LXML2_QUERY_BACKEND}"
    "LXML2_QUERY_XPATH3 ${XSEL_USE_XPATH3}"
    "LXML2_QUERY_PUBLIC_XPATH_DEPS ${XSEL_USE_XPATH3}")

if(TARGET lxml2-query)
  # GCC 15+ no longer transitively provides <cstdint> in TagSelector.cpp.
  target_compile_options(lxml2-query PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-include cstdint>)
endif()

if(XSEL_USE_QUICKJS)
  CPMAddPackage(
    NAME quickjs
    GITHUB_REPOSITORY quickjs-ng/quickjs
    GIT_TAG v0.18.0
    GIT_SHALLOW TRUE
    SYSTEM ON
    OPTIONS
      "BUILD_SHARED_LIBS OFF"
      "QJS_BUILD_CLI OFF"
      "QJS_BUILD_EXAMPLES OFF"
      "QJS_ENABLE_ASAN OFF"
      "QJS_ENABLE_UBSAN OFF")
endif()

if(BUILD_TESTING AND NOT DEFINED SCRAPERPY_VERSION_INFO)
  CPMAddPackage(
    NAME Catch2
    GITHUB_REPOSITORY catchorg/Catch2
    GIT_TAG v3.16.1
    GIT_SHALLOW TRUE
    SYSTEM ON)
endif()

set(XSEL_WARN_FLAGS
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /external:W0 /utf-8>
  $<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3>)

# ── Common library ───────────────────────────────────────────────────────────
add_library(xsel_common STATIC
  src/common/json_utils.cpp)

target_include_directories(xsel_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(xsel_common PUBLIC cxx_std_20)
target_compile_options(xsel_common PRIVATE ${XSEL_WARN_FLAGS})
target_link_libraries(xsel_common PUBLIC jsoncons utf8proc)

# ── Digger library ───────────────────────────────────────────────────────────
add_library(digger STATIC
  src/digger/tokenizer.cpp
  src/digger/digger.cpp)

target_include_directories(digger PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(digger PUBLIC cxx_std_20)
target_compile_options(digger PRIVATE ${XSEL_WARN_FLAGS})
target_link_libraries(digger PUBLIC xsel_common jsoncons)

if(XSEL_USE_WARC AND NOT EMSCRIPTEN)
  find_package(ZLIB QUIET)
  if(NOT ZLIB_FOUND)
    message(STATUS "xsel2: ZLIB not found on system; fetching madler/zlib via CPM")
    CPMAddPackage(
      NAME zlib
      GITHUB_REPOSITORY madler/zlib
      GIT_TAG v1.3.1
      GIT_SHALLOW TRUE
      SYSTEM ON
      OPTIONS
        "ZLIB_BUILD_EXAMPLES OFF")
    if(TARGET zlibstatic AND NOT TARGET ZLIB::ZLIB)
      add_library(ZLIB::ZLIB ALIAS zlibstatic)
    endif()
  endif()

  find_package(zstd QUIET)
  if(TARGET zstd::libzstd_static AND NOT TARGET XSEL_ZSTD)
    add_library(XSEL_ZSTD ALIAS zstd::libzstd_static)
  elseif(TARGET zstd::libzstd_shared AND NOT TARGET XSEL_ZSTD)
    add_library(XSEL_ZSTD ALIAS zstd::libzstd_shared)
  elseif(TARGET zstd::libzstd AND NOT TARGET XSEL_ZSTD)
    add_library(XSEL_ZSTD ALIAS zstd::libzstd)
  endif()
  if(NOT TARGET XSEL_ZSTD)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(LIBZSTD QUIET IMPORTED_TARGET libzstd)
      if(TARGET PkgConfig::LIBZSTD)
        add_library(XSEL_ZSTD ALIAS PkgConfig::LIBZSTD)
      endif()
    endif()
  endif()
  if(NOT TARGET XSEL_ZSTD)
    message(STATUS "xsel2: zstd not found on system; fetching facebook/zstd via CPM")
    CPMAddPackage(
      NAME zstd
      GITHUB_REPOSITORY facebook/zstd
      GIT_TAG v1.5.7
      GIT_SHALLOW TRUE
      SOURCE_SUBDIR build/cmake
      SYSTEM ON
      OPTIONS
        "ZSTD_BUILD_PROGRAMS OFF"
        "ZSTD_BUILD_TESTS OFF"
        "ZSTD_BUILD_SHARED OFF")
    if(TARGET libzstd_static)
      add_library(XSEL_ZSTD ALIAS libzstd_static)
    endif()
  endif()

  find_package(miniz QUIET)
  if(NOT TARGET miniz)
    message(STATUS "xsel2: miniz not found on system; fetching richgel999/miniz via CPM")
    CPMAddPackage(
      NAME miniz
      GITHUB_REPOSITORY richgel999/miniz
      GIT_TAG 3.0.2
      GIT_SHALLOW TRUE
      SYSTEM ON
      OPTIONS
        "BUILD_EXAMPLES OFF"
        "BUILD_TESTS OFF"
        "AMALGAMATE_SOURCES OFF"
        "INSTALL_PROJECT OFF")
  endif()
endif()

# ── Query library (JMESPath + JSONPath) ──────────────────────────────────────
add_library(xsel_query STATIC
  src/query/json_query.cpp)

target_include_directories(xsel_query PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(xsel_query PUBLIC cxx_std_20)
target_compile_options(xsel_query PRIVATE ${XSEL_WARN_FLAGS})
target_link_libraries(xsel_query PUBLIC jsoncons)

# ── Scraper library ──────────────────────────────────────────────────────────
add_library(scraper STATIC
  src/scraper/merge.cpp
  src/scraper/extractor.cpp
  src/scraper/scraper.cpp
  src/scraper/dsl/lexer.cpp
  src/scraper/dsl/value.cpp
  src/scraper/dsl/step_registry.cpp
  src/scraper/dsl/step_registry_core.cpp
  src/scraper/dsl/step_registry_ext.cpp
  src/scraper/dsl_parser.cpp
  src/scraper/steps/text_steps.cpp
  src/scraper/steps/regex_steps.cpp
  src/scraper/steps/dom_steps.cpp
  src/scraper/steps/xpath_steps.cpp
  src/scraper/steps/control_flow_steps.cpp
  src/scraper/steps/extraction_steps.cpp
  src/scraper/steps/microdata_step.cpp
  src/scraper/steps/readability_step.cpp
  src/scraper/steps/block_steps.cpp
  src/scraper/steps/dict_steps.cpp
  src/scraper/steps/json_steps.cpp
  src/scraper/steps/metadata_steps.cpp
  src/scraper/steps/coins_step.cpp
  src/scraper/steps/microformats_step.cpp
  src/scraper/steps/rdfa_step.cpp
  src/scraper/steps/type_steps.cpp
  src/scraper/steps/date_duration_steps.cpp
  src/scraper/steps/price_bytes_steps.cpp
  src/scraper/steps/url_steps.cpp
  src/scraper/steps/js_steps.cpp
  src/scraper/js/dom_mut.cpp)

if(XSEL_USE_PHONE)
  target_sources(scraper PRIVATE src/scraper/steps/phone_backend.cpp)
  target_compile_definitions(scraper PUBLIC XSEL_USE_PHONE)

  if(XSEL_USE_LIBPHONENUMBER)
    if(EMSCRIPTEN)
      message(FATAL_ERROR "XSEL_USE_LIBPHONENUMBER is not supported on Emscripten/WASM; use the default light phone engine (XSEL_USE_LIBPHONENUMBER=OFF).")
    endif()

    set(_XSEL_LIBPHONE_FOUND FALSE)
    if(NOT XSEL_FETCH_LIBPHONENUMBER STREQUAL "ON")
      # Homebrew's libphonenumber-targets.cmake references Boost::date_time / Boost::system
      # without calling find_dependency(Boost) in libphonenumber-config.cmake.
      # Use CONFIG mode to load upstream BoostConfig.cmake and avoid CMP0167 warnings.
      find_package(Boost CONFIG QUIET OPTIONAL_COMPONENTS date_time system thread)
      find_package(libphonenumber CONFIG QUIET)
      if(TARGET libphonenumber::phonenumber OR TARGET phonenumber)
        set(_XSEL_LIBPHONE_FOUND TRUE)
      else()
        find_path(_XSEL_LIBPHONE_INC phonenumbers/phonenumberutil.h)
        find_library(_XSEL_LIBPHONE_LIB NAMES phonenumber)
        if(_XSEL_LIBPHONE_INC AND _XSEL_LIBPHONE_LIB)
          add_library(xsel_system_libphonenumber UNKNOWN IMPORTED)
          set_target_properties(xsel_system_libphonenumber PROPERTIES
            IMPORTED_LOCATION "${_XSEL_LIBPHONE_LIB}"
            INTERFACE_INCLUDE_DIRECTORIES "${_XSEL_LIBPHONE_INC}")
          set(_XSEL_LIBPHONE_FOUND TRUE)
        endif()
      endif()
      if(WIN32 AND _XSEL_LIBPHONE_FOUND)
        # Upstream libphonenumber-targets.cmake links raw Protobuf/ICU library paths
        # instead of imported targets, omitting transitive static deps (absl::status,
        # utf8_range, ICU::data) on static builds like vcpkg x64-windows-static-md.
        find_package(protobuf CONFIG QUIET)
        find_package(ICU QUIET COMPONENTS uc i18n OPTIONAL_COMPONENTS data)
      endif()
    endif()

    if(NOT _XSEL_LIBPHONE_FOUND)
      if(XSEL_FETCH_LIBPHONENUMBER STREQUAL "OFF")
        message(FATAL_ERROR
          "XSEL_USE_LIBPHONENUMBER=ON and XSEL_FETCH_LIBPHONENUMBER=OFF, but system libphonenumber was not found. "
          "Install libphonenumber (e.g. 'vcpkg install libphonenumber', 'apt install libphonenumber-dev', or 'brew install libphonenumber'), "
          "or set XSEL_FETCH_LIBPHONENUMBER=AUTO.")
      endif()
      find_package(ICU REQUIRED COMPONENTS uc i18n)
      find_package(Protobuf REQUIRED)
      CPMAddPackage(
        NAME libphonenumber
        GITHUB_REPOSITORY google/libphonenumber
        GIT_TAG v8.13.52
        GIT_SHALLOW TRUE
        SYSTEM ON
        SOURCE_SUBDIR cpp
        OPTIONS
          "BUILD_TESTING OFF"
          "BUILD_GEOCODER OFF"
          "BUILD_SHARED_LIB OFF")
    endif()

    target_compile_definitions(scraper PUBLIC XSEL_USE_LIBPHONENUMBER)
    set(_XSEL_LIBPHONE_TARGET "")
    if(TARGET libphonenumber::phonenumber)
      set(_XSEL_LIBPHONE_TARGET libphonenumber::phonenumber)
    elseif(TARGET phonenumber)
      set(_XSEL_LIBPHONE_TARGET phonenumber)
    elseif(TARGET phonenumber-static)
      set(_XSEL_LIBPHONE_TARGET phonenumber-static)
    elseif(TARGET xsel_system_libphonenumber)
      set(_XSEL_LIBPHONE_TARGET xsel_system_libphonenumber)
    endif()
    if(_XSEL_LIBPHONE_TARGET)
      message(STATUS "xsel2: Using libphonenumber target '${_XSEL_LIBPHONE_TARGET}'")
    endif()
  endif()
endif()

target_include_directories(scraper PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(scraper PUBLIC cxx_std_20)
target_compile_options(scraper PRIVATE ${XSEL_WARN_FLAGS})
if(XSEL_USE_XPATH3)
  target_compile_definitions(scraper PUBLIC XSEL_USE_XPATH3)
endif()
if(XSEL_USE_AES)
  target_compile_definitions(scraper PUBLIC XSEL_USE_AES)
endif()
target_sources(scraper PRIVATE src/scraper/js/js_debug.cpp)
if(XSEL_USE_QUICKJS)
  target_sources(scraper PRIVATE
    src/scraper/js/quickjs_session.cpp
    src/scraper/js/quickjs_dom_bindings.cpp
    src/scraper/js/quickjs_debug.cpp)
  target_compile_definitions(scraper PUBLIC XSEL_USE_QUICKJS)
  target_link_libraries(scraper PRIVATE qjs)
endif()
target_link_libraries(scraper PUBLIC
  xsel_common
  digger
  xsel_query
  jsoncons
  mgp::lxml2-query
  re2::re2
  absl::strings
  absl::flat_hash_map
  absl::flat_hash_set
  absl::time
  utf8proc)
if(_XSEL_LIBPHONE_TARGET)
  # Link libphonenumber after CPM absl::* so its system/vcpkg include dirs
  # never shadow _deps/absl-src on MSVC or Unix.
  target_link_libraries(scraper PUBLIC ${_XSEL_LIBPHONE_TARGET})
  if(WIN32)
    if(TARGET protobuf::libprotobuf-lite)
      target_link_libraries(scraper PUBLIC protobuf::libprotobuf-lite)
    endif()
    if(TARGET ICU::data)
      target_link_libraries(scraper PUBLIC ICU::data)
    endif()
  endif()
endif()

# ── WARC archive library ─────────────────────────────────────────────────────
if(XSEL_USE_WARC AND NOT EMSCRIPTEN)
  add_library(xsel_warc STATIC
    src/warc/byte_source.cpp
    src/warc/stream_codec.cpp
    src/warc/zlib_stream.cpp
    src/warc/zstd_stream.cpp
    src/warc/buffered_stream.cpp
    src/warc/http_payload.cpp
    src/warc/warc_reader.cpp
    src/warc/byte_sink.cpp
    src/warc/warc_writer.cpp
    src/warc/wacz_source.cpp
    src/warc/warc_pipeline.cpp)
  target_include_directories(xsel_warc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_features(xsel_warc PUBLIC cxx_std_20)
  target_compile_options(xsel_warc PRIVATE ${XSEL_WARN_FLAGS})
  target_link_libraries(xsel_warc PUBLIC
    xsel_common
    ZLIB::ZLIB
    XSEL_ZSTD
    miniz
    absl::strings
    absl::flat_hash_map
    jsoncons)
endif()

# ── Python module target ─────────────────────────────────────────────────────
if(NOT EMSCRIPTEN)
  pybind11_add_module(_scraperpy
    src/python/module.cpp
    src/python/bindings_scraper.cpp
    src/python/bindings_utils.cpp
    src/python/bindings_warc.cpp)
  target_include_directories(_scraperpy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_features(_scraperpy PRIVATE cxx_std_20)
  target_compile_options(_scraperpy PRIVATE ${XSEL_WARN_FLAGS})
  target_link_libraries(_scraperpy PRIVATE scraper)
  if(XSEL_USE_WARC)
    target_link_libraries(_scraperpy PRIVATE xsel_warc)
    target_compile_definitions(_scraperpy PRIVATE XSEL_USE_WARC)
  endif()

  if(DEFINED SCRAPERPY_VERSION_INFO)
    target_compile_definitions(_scraperpy
      PRIVATE SCRAPERPY_VERSION_INFO="${SCRAPERPY_VERSION_INFO}")
  endif()

  if(SKBUILD)
    install(TARGETS _scraperpy LIBRARY DESTINATION scraperpy)
    install(FILES scraperpy-stubs/_scraperpy.pyi DESTINATION scraperpy)
  endif()
endif()

# ── WebAssembly target ───────────────────────────────────────────────────────
if(XSEL_BUILD_WASM AND EMSCRIPTEN)
  add_executable(xsel2_wasm src/wasm/wasm_entry.cpp)
  target_compile_features(xsel2_wasm PRIVATE cxx_std_20)
  target_compile_options(xsel2_wasm PRIVATE ${XSEL_WARN_FLAGS})
  if(XSEL_ENABLE_DEBUG_TRACE)
    target_link_libraries(xsel2_wasm PRIVATE xsel_debug)
  else()
    target_link_libraries(xsel2_wasm PRIVATE scraper)
  endif()
  set_target_properties(xsel2_wasm PROPERTIES
    OUTPUT_NAME "xsel2"
    SUFFIX ".js")
  target_link_options(xsel2_wasm PRIVATE
    "--bind"
    "-sMODULARIZE=1"
    "-sEXPORT_ES6=1"
    "-sEXPORT_NAME=createXsel2Module"
    "-sENVIRONMENT=web,worker,node"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sINITIAL_MEMORY=33554432")
endif()

# ── Executables & Tests ──────────────────────────────────────────────────────
if(NOT DEFINED SCRAPERPY_VERSION_INFO AND NOT EMSCRIPTEN)
  find_package(Threads REQUIRED)

  add_executable(xsel2
    src/cli/main.cpp
    src/cli/cli_options.cpp
    src/cli/cli_runners.cpp)
  target_compile_features(xsel2 PRIVATE cxx_std_20)
  target_compile_options(xsel2 PRIVATE ${XSEL_WARN_FLAGS})
  target_link_libraries(xsel2 PRIVATE scraper Threads::Threads)
  if(XSEL_USE_WARC)
    target_link_libraries(xsel2 PRIVATE xsel_warc)
    target_compile_definitions(xsel2 PRIVATE XSEL_USE_WARC)
  endif()

  if(BUILD_TESTING)
    file(GLOB_RECURSE XSEL_CPP_TEST_SOURCES CONFIGURE_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
    if(NOT XSEL_USE_QUICKJS)
      list(FILTER XSEL_CPP_TEST_SOURCES EXCLUDE REGEX
        ".*/tests/steps/(test_browser_shims|test_js_debug|test_quickjs_session|test_steps_quickjs)\\.cpp$")
    endif()
    add_executable(xsel_tests ${XSEL_CPP_TEST_SOURCES})
    target_compile_features(xsel_tests PRIVATE cxx_std_20)
    target_compile_options(xsel_tests PRIVATE ${XSEL_WARN_FLAGS})
    target_link_libraries(xsel_tests PRIVATE scraper Catch2::Catch2WithMain)
  if(XSEL_USE_WARC)
    target_link_libraries(xsel_tests PRIVATE xsel_warc)
    target_compile_definitions(xsel_tests PRIVATE XSEL_USE_WARC)
  endif()

    list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
    include(Catch)
    catch_discover_tests(xsel_tests)

    add_test(
      NAME cli_integration_tests
      COMMAND ${CMAKE_COMMAND}
        -DXSEL_BIN=$<TARGET_FILE:xsel2>
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cli_tests.cmake)

    find_program(UV_EXECUTABLE uv)
    if(UV_EXECUTABLE AND Python_EXECUTABLE)
      if(WIN32)
        set(_xsel_py_path "$<TARGET_FILE_DIR:_scraperpy>\\;${CMAKE_CURRENT_SOURCE_DIR}")
      else()
        set(_xsel_py_path "$<TARGET_FILE_DIR:_scraperpy>:${CMAKE_CURRENT_SOURCE_DIR}")
      endif()
      add_test(
        NAME python_pytest
        COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
                pytest ${CMAKE_CURRENT_SOURCE_DIR}/tests/python -v)
      set(_xsel_py_env "PYTHONPATH=${_xsel_py_path}")
      if(NOT WIN32 AND (CMAKE_CXX_FLAGS MATCHES "-fsanitize=address" OR CMAKE_C_FLAGS MATCHES "-fsanitize=address"))
        set(_asan_rt_name "libasan.so")
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
          if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
            set(_asan_rt_name "libclang_rt.asan-aarch64.so")
          else()
            set(_asan_rt_name "libclang_rt.asan-x86_64.so")
          endif()
        endif()
        execute_process(
          COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=${_asan_rt_name}
          OUTPUT_VARIABLE _asan_rt_path
          OUTPUT_STRIP_TRAILING_WHITESPACE
          ERROR_QUIET)
        if(_asan_rt_path AND EXISTS "${_asan_rt_path}")
          set(_xsel_asan_py_env "LD_PRELOAD=${_asan_rt_path}" "ASAN_OPTIONS=detect_leaks=0")
          list(APPEND _xsel_py_env ${_xsel_asan_py_env})
        endif()
      endif()
      set_tests_properties(python_pytest PROPERTIES
        ENVIRONMENT "${_xsel_py_env}")

      add_test(
        NAME cli_pytest
        COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
                pytest ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.py -v)
      set_tests_properties(cli_pytest PROPERTIES
        ENVIRONMENT "XSEL_BIN=$<TARGET_FILE:xsel2>;XSEL_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
  endif()

  install(TARGETS _scraperpy LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(TARGETS xsel2 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(XSEL_ENABLE_DEBUG_TRACE)
  target_compile_definitions(scraper PUBLIC XSEL_ENABLE_DEBUG_TRACE)
  add_subdirectory(packages/xsel_debug)
endif()

# ── Suppress compiler warnings on third-party targets (opt-in) ───────────────
if(XSEL_SUPPRESS_THIRD_PARTY_WARNINGS)
  function(_xsel_suppress_warnings_in_dir dir)
    get_property(_src_dir DIRECTORY "${dir}" PROPERTY SOURCE_DIR)
    cmake_path(IS_PREFIX CMAKE_CURRENT_SOURCE_DIR "${_src_dir}" NORMALIZE _in_repo)
    cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${_src_dir}" NORMALIZE _in_build)

    if(NOT (_in_repo AND NOT _in_build))
      get_property(_targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
      foreach(_tgt IN LISTS _targets)
        get_target_property(_imported "${_tgt}" IMPORTED)
        if(_imported)
          continue()
        endif()
        get_target_property(_type "${_tgt}" TYPE)
        if(_type MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY|EXECUTABLE)$")
          if(MSVC)
            get_target_property(_opts "${_tgt}" COMPILE_OPTIONS)
            if(_opts)
              list(FILTER _opts EXCLUDE REGEX "^/W[0-4]$")
              set_target_properties("${_tgt}" PROPERTIES COMPILE_OPTIONS "${_opts}")
            endif()
            target_compile_options("${_tgt}" PRIVATE /w)
          else()
            target_compile_options("${_tgt}" PRIVATE -w)
          endif()
        endif()
      endforeach()
    endif()

    get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(_subdir IN LISTS _subdirs)
      _xsel_suppress_warnings_in_dir("${_subdir}")
    endforeach()
  endfunction()

  get_property(_xsel_dep_subdirs DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY SUBDIRECTORIES)
  foreach(_xsel_dep_subdir IN LISTS _xsel_dep_subdirs)
    _xsel_suppress_warnings_in_dir("${_xsel_dep_subdir}")
  endforeach()
endif()
