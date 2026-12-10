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
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

if(SKBUILD AND NOT DEFINED SCRAPERPY_VERSION_INFO AND DEFINED SKBUILD_PROJECT_VERSION)
  set(SCRAPERPY_VERSION_INFO "${SKBUILD_PROJECT_VERSION}")
endif()

if(DEFINED SCRAPERPY_VERSION_INFO)
  message(STATUS "Project version (from Python packaging): ${SCRAPERPY_VERSION_INFO}")
endif()

include(Options)
include(CompilerFlags)
include(Dependencies)

add_subdirectory(src)

if(XSEL_ENABLE_DEBUG_TRACE)
  target_compile_definitions(scraper PUBLIC XSEL_ENABLE_DEBUG_TRACE)
  add_subdirectory(packages/xsel_debug)
endif()

if(NOT DEFINED SCRAPERPY_VERSION_INFO AND NOT EMSCRIPTEN AND BUILD_TESTING)
  add_subdirectory(tests)
endif()

if(XSEL_SUPPRESS_THIRD_PARTY_WARNINGS)
  xsel_suppress_third_party_warnings()
endif()
