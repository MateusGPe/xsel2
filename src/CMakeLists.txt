# ── Common library ───────────────────────────────────────────────────────────
add_library(xsel_common STATIC
  common/json_utils.cpp)

target_include_directories(xsel_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
xsel_configure_target(xsel_common SCOPE PUBLIC)
target_link_libraries(xsel_common PUBLIC jsoncons utf8proc)

# ── Digger library ───────────────────────────────────────────────────────────
add_library(digger STATIC
  digger/tokenizer.cpp
  digger/digger.cpp)

target_include_directories(digger PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
xsel_configure_target(digger SCOPE PUBLIC)
target_link_libraries(digger PUBLIC xsel_common jsoncons)

# ── Query library (JMESPath + JSONPath) ──────────────────────────────────────
add_library(xsel_query STATIC
  query/json_query.cpp)

target_include_directories(xsel_query PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
xsel_configure_target(xsel_query SCOPE PUBLIC)
target_link_libraries(xsel_query PUBLIC jsoncons)

# ── Browser DOM adapter (WASM-only) ──────────────────────────────────────────
if(XSEL_USE_BROWSER_DOM)
  add_library(browser_dom STATIC
    browser_dom/browser_dom_bridge.cpp
    browser_dom/browser_document.cpp
    browser_dom/browser_node.cpp)
  target_include_directories(browser_dom PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/browser_dom)
  xsel_configure_target(browser_dom SCOPE PUBLIC)
  target_compile_definitions(browser_dom PUBLIC XSEL_USE_BROWSER_DOM)
endif()

# ── Scraper library ──────────────────────────────────────────────────────────
add_library(scraper STATIC
  scraper/merge.cpp
  scraper/extractor.cpp
  scraper/scraper.cpp
  scraper/dsl/lexer.cpp
  scraper/dsl/value.cpp
  scraper/dsl/step_registry.cpp
  scraper/dsl/step_registry_core.cpp
  scraper/dsl/step_registry_ext.cpp
  scraper/dsl_parser.cpp
  scraper/steps/text_steps.cpp
  scraper/steps/regex_steps.cpp
  scraper/steps/dom_steps.cpp
  scraper/steps/xpath_steps.cpp
  scraper/steps/control_flow_steps.cpp
  scraper/steps/extraction_steps.cpp
  scraper/steps/microdata_step.cpp
  scraper/steps/readability_step.cpp
  scraper/steps/block_steps.cpp
  scraper/steps/dict_steps.cpp
  scraper/steps/json_steps.cpp
  scraper/steps/metadata_steps.cpp
  scraper/steps/coins_step.cpp
  scraper/steps/microformats_step.cpp
  scraper/steps/rdfa_step.cpp
  scraper/steps/type_steps.cpp
  scraper/steps/date_duration_steps.cpp
  scraper/steps/price_bytes_steps.cpp
  scraper/steps/url_steps.cpp
  scraper/steps/js_steps.cpp
  scraper/js/dom_mut.cpp
  scraper/js/js_debug.cpp)

if(XSEL_USE_PHONE)
  target_sources(scraper PRIVATE scraper/steps/phone_backend.cpp)
  target_compile_definitions(scraper PUBLIC XSEL_USE_PHONE)
  if(XSEL_USE_LIBPHONENUMBER)
    target_compile_definitions(scraper PUBLIC XSEL_USE_LIBPHONENUMBER)
  endif()
endif()

target_include_directories(scraper PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
xsel_configure_target(scraper SCOPE PUBLIC)
if(XSEL_USE_XPATH3)
  target_compile_definitions(scraper PUBLIC XSEL_USE_XPATH3)
endif()
if(XSEL_USE_AES)
  target_compile_definitions(scraper PUBLIC XSEL_USE_AES)
endif()
if(XSEL_USE_QUICKJS)
  target_sources(scraper PRIVATE
    scraper/js/quickjs_session.cpp
    scraper/js/quickjs_dom_bindings.cpp
    scraper/js/quickjs_debug.cpp)
  target_compile_definitions(scraper PUBLIC XSEL_USE_QUICKJS)
  target_link_libraries(scraper PRIVATE qjs)
endif()
if(XSEL_USE_BROWSER_DOM)
  target_sources(scraper PRIVATE scraper/js/browser_js_session.cpp)
endif()
if(XSEL_USE_EIDOS)
  target_sources(scraper PRIVATE scraper/steps/eidos_steps.cpp)
  target_compile_definitions(scraper PUBLIC XSEL_USE_EIDOS=1)
  target_link_libraries(scraper PRIVATE eidos::eidos)
else()
  target_compile_definitions(scraper PUBLIC XSEL_USE_EIDOS=0)
endif()
target_link_libraries(scraper PUBLIC
  xsel_common
  digger
  xsel_query
  jsoncons
  $<IF:$<BOOL:${XSEL_USE_BROWSER_DOM}>,browser_dom,mgp::lxml2-query>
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
    warc/byte_source.cpp
    warc/stream_codec.cpp
    warc/zlib_stream.cpp
    warc/zstd_stream.cpp
    warc/buffered_stream.cpp
    warc/http_payload.cpp
    warc/warc_reader.cpp
    warc/byte_sink.cpp
    warc/warc_writer.cpp
    warc/wacz_source.cpp
    warc/warc_pipeline.cpp)
  target_include_directories(xsel_warc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  xsel_configure_target(xsel_warc SCOPE PUBLIC)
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
    python/module.cpp
    python/bindings_scraper.cpp
    python/bindings_utils.cpp
    python/bindings_warc.cpp)
  target_include_directories(_scraperpy PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  xsel_configure_target(_scraperpy)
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
    install(FILES ${PROJECT_SOURCE_DIR}/scraperpy-stubs/_scraperpy.pyi DESTINATION scraperpy)
  endif()
endif()

# ── WebAssembly target ───────────────────────────────────────────────────────
if(XSEL_BUILD_WASM AND EMSCRIPTEN)
  if(XSEL_USE_BROWSER_DOM)
    add_executable(xsel2_wasm wasm/wasm_browser_dom_entry.cpp)
  else()
    add_executable(xsel2_wasm wasm/wasm_playground_entry.cpp)
  endif()
  xsel_configure_target(xsel2_wasm)
  if(XSEL_ENABLE_DEBUG_TRACE)
    target_link_libraries(xsel2_wasm PRIVATE xsel_debug)
  else()
    target_link_libraries(xsel2_wasm PRIVATE scraper)
  endif()
  set_target_properties(xsel2_wasm PROPERTIES
    OUTPUT_NAME "xsel2"
    SUFFIX ".js"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  target_link_options(xsel2_wasm PRIVATE
    "--bind"
    "-sMODULARIZE=1"
    "-sEXPORT_ES6=1"
    "-sEXPORT_NAME=createXsel2Module"
    "-sENVIRONMENT=web,worker,node"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sINITIAL_MEMORY=33554432")
endif()

# ── CLI executable & install rules ───────────────────────────────────────────
if(NOT DEFINED SCRAPERPY_VERSION_INFO AND NOT EMSCRIPTEN)
  find_package(Threads REQUIRED)

  add_executable(xsel2
    cli/main.cpp
    cli/cli_options.cpp
    cli/cli_runners.cpp)
  set_target_properties(xsel2 PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  xsel_configure_target(xsel2)
  target_link_libraries(xsel2 PRIVATE scraper Threads::Threads)
  if(XSEL_USE_WARC)
    target_link_libraries(xsel2 PRIVATE xsel_warc)
    target_compile_definitions(xsel2 PRIVATE XSEL_USE_WARC)
  endif()

  install(TARGETS _scraperpy LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(TARGETS xsel2 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
