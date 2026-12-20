include(${CMAKE_CURRENT_LIST_DIR}/CPM.cmake)

# ── Core & Parser Dependencies ───────────────────────────────────────────────
if(NOT XSEL_USE_BROWSER_DOM AND LXML2_QUERY_BACKEND STREQUAL "LIBXML2")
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
  GIT_TAG a0fa13347bbaae58665d02161fce9b00c25194a3
  SYSTEM ON
  OPTIONS
    "JSONCONS_BUILD_TESTS OFF")

# Work around infinite loop in jsoncons v1.10.0 JMESPath compiler:
# expr_state::function_expression has `default: break;` without advancing p_
# or setting an error code, hanging on unexpected bytes like `sort_by(@, &pri\xe8ce)`.
if(jsoncons_ADDED AND EXISTS "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp")
  file(READ "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" _xsel_jmespath_hpp)
  set(_xsel_jmespath_bug
"                            case ')':\n                            {\n                                push_token(token<Json>(end_function_arg), resources, output_stack, ec);\n                                if (JSONCONS_UNLIKELY(ec)) {return jmespath_expression{};}\n                                state_stack.pop_back(); \n                                ++p_;\n                                ++column_;\n                                break;\n                            }\n                            default:\n                                break;")
  set(_xsel_jmespath_fix
"                            case ')':\n                            {\n                                push_token(token<Json>(end_function_arg), resources, output_stack, ec);\n                                if (JSONCONS_UNLIKELY(ec)) {return jmespath_expression{};}\n                                state_stack.pop_back(); \n                                ++p_;\n                                ++column_;\n                                break;\n                            }\n                            default:\n                                ec = jmespath_errc::syntax_error;\n                                return jmespath_expression{};")
  string(FIND "${_xsel_jmespath_hpp}" "${_xsel_jmespath_bug}" _xsel_jmespath_pos)
  if(NOT _xsel_jmespath_pos EQUAL -1)
    string(REPLACE "${_xsel_jmespath_bug}" "${_xsel_jmespath_fix}" _xsel_jmespath_hpp "${_xsel_jmespath_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" "${_xsel_jmespath_hpp}")
    message(STATUS "Patched jsoncons jmespath.hpp to avoid infinite loop in expr_state::function_expression")
  endif()

  # Work around heap-buffer-overflow in jsoncons v1.10.0 JMESPath compiler:
  # expr_state::rhs_expression pops state_stack on unmatched ')' without checking
  # if the stack has a parent frame, causing state_stack.back() on an empty vector.
  set(_xsel_jmespath_rparen_bug
"                            case ')':\n                            {\n                                state_stack.pop_back();\n                                break;\n                            }")
  set(_xsel_jmespath_rparen_fix
"                            case ')':\n                            {\n                                if (state_stack.size() <= 1)\n                                {\n                                    ec = jmespath_errc::syntax_error;\n                                    return jmespath_expression{};\n                                }\n                                state_stack.pop_back();\n                                break;\n                            }")
  string(FIND "${_xsel_jmespath_hpp}" "${_xsel_jmespath_rparen_bug}" _xsel_jmespath_rparen_pos)
  if(NOT _xsel_jmespath_rparen_pos EQUAL -1)
    string(REPLACE "${_xsel_jmespath_rparen_bug}" "${_xsel_jmespath_rparen_fix}" _xsel_jmespath_hpp "${_xsel_jmespath_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" "${_xsel_jmespath_hpp}")
    message(STATUS "Patched jsoncons jmespath.hpp to reject unmatched ')' in expr_state::rhs_expression")
  endif()

  # Work around infinite loop in jsoncons v1.10.0 JMESPath compiler:
  # expr_state::multi_select_hash hits `break;` on '*', ']', '?', ':', '-', or
  # digits without advancing p_ or setting an error code, hanging on inputs like `{5]`.
  set(_xsel_jmespath_msh_bug
"                    case expr_state::multi_select_hash:\n                        switch(*p_)\n                        {\n                            case '*':\n                            case ']':\n                            case '?':\n                            case ':':\n                            case '-':case '0':case '1':case '2':case '3':case '4':case '5':case '6':case '7':case '8':case '9':\n                                break;")
  set(_xsel_jmespath_msh_fix
"                    case expr_state::multi_select_hash:\n                        switch(*p_)\n                        {\n                            case '*':\n                            case ']':\n                            case '?':\n                            case ':':\n                            case '-':case '0':case '1':case '2':case '3':case '4':case '5':case '6':case '7':case '8':case '9':\n                                ec = jmespath_errc::expected_key;\n                                return jmespath_expression{};")
  string(FIND "${_xsel_jmespath_hpp}" "${_xsel_jmespath_msh_bug}" _xsel_jmespath_msh_pos)
  if(NOT _xsel_jmespath_msh_pos EQUAL -1)
    string(REPLACE "${_xsel_jmespath_msh_bug}" "${_xsel_jmespath_msh_fix}" _xsel_jmespath_hpp "${_xsel_jmespath_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" "${_xsel_jmespath_hpp}")
    message(STATUS "Patched jsoncons jmespath.hpp to avoid infinite loop in expr_state::multi_select_hash")
  endif()
endif()

# Work around signed integer overflow, division by zero, and INT64_MIN UB in
# jsoncons v1.10.0 JSONPath arithmetic operators (unary minus, +, -, *, /, %).
if(jsoncons_ADDED AND EXISTS "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jsonpath/token_evaluator.hpp")
  file(READ "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jsonpath/token_evaluator.hpp" _xsel_jp_eval_hpp)
  set(_xsel_jp_eval_modified FALSE)

  set(_xsel_jp_neg_bug
"            if (val.is_int64())\n            {\n                return Json(-val.template as<int64_t>(), semantic_tag::none);\n            }")
  set(_xsel_jp_neg_fix
"            if (val.is_int64())\n            {\n                const int64_t v = val.template as<int64_t>();\n                if (v == INT64_MIN)\n                {\n                    return Json(static_cast<double>(v) * -1.0, semantic_tag::none);\n                }\n                return Json(-v, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_neg_bug}" _xsel_jp_neg_pos)
  if(NOT _xsel_jp_neg_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_neg_bug}" "${_xsel_jp_neg_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard unary_minus_operator against INT64_MIN overflow")
  endif()

  set(_xsel_jp_add_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() + rhs.template as<int64_t>())), semantic_tag::none);\n            }")
  set(_xsel_jp_add_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if ((r > 0 && l > INT64_MAX - r) || (r < 0 && l < INT64_MIN - r))\n                {\n                    return Json(static_cast<double>(l) + static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l + r, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_add_bug}" _xsel_jp_add_pos)
  if(NOT _xsel_jp_add_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_add_bug}" "${_xsel_jp_add_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard plus_operator against signed overflow")
  endif()

  set(_xsel_jp_sub_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() - rhs.template as<int64_t>())), semantic_tag::none);\n            }")
  set(_xsel_jp_sub_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if ((r < 0 && l > INT64_MAX + r) || (r > 0 && l < INT64_MIN + r))\n                {\n                    return Json(static_cast<double>(l) - static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l - r, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_sub_bug}" _xsel_jp_sub_pos)
  if(NOT _xsel_jp_sub_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_sub_bug}" "${_xsel_jp_sub_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard minus_operator against signed overflow")
  endif()

  set(_xsel_jp_mul_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() * rhs.template as<int64_t>())), semantic_tag::none);\n            }")
  set(_xsel_jp_mul_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                const bool overflow =\n                    (l > 0 && r > 0 && l > INT64_MAX / r) ||\n                    (l > 0 && r < 0 && r < INT64_MIN / l) ||\n                    (l < 0 && r > 0 && l < INT64_MIN / r) ||\n                    (l < 0 && r < 0 && l < INT64_MAX / r);\n                if (overflow)\n                {\n                    return Json(static_cast<double>(l) * static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l * r, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_mul_bug}" _xsel_jp_mul_pos)
  if(NOT _xsel_jp_mul_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_mul_bug}" "${_xsel_jp_mul_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard mult_operator against signed overflow")
  endif()

  set(_xsel_jp_div_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() / rhs.template as<int64_t>())), semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                return Json((lhs.template as<uint64_t>() / rhs.template as<uint64_t>()), semantic_tag::none);\n            }")
  set(_xsel_jp_div_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                if (l == INT64_MIN && r == -1)\n                {\n                    return Json(static_cast<double>(l) / static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l / r, semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                const uint64_t r = rhs.template as<uint64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                return Json((lhs.template as<uint64_t>() / r), semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_div_bug}" _xsel_jp_div_pos)
  if(NOT _xsel_jp_div_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_div_bug}" "${_xsel_jp_div_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard div_operator against zero/overflow")
  endif()

  set(_xsel_jp_mod_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() % rhs.template as<int64_t>())), semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                return Json((lhs.template as<uint64_t>() % rhs.template as<uint64_t>()), semantic_tag::none);\n            }")
  set(_xsel_jp_mod_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                if (l == INT64_MIN && r == -1)\n                {\n                    return Json(int64_t(0), semantic_tag::none);\n                }\n                return Json(l % r, semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                const uint64_t r = rhs.template as<uint64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                return Json((lhs.template as<uint64_t>() % r), semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_mod_bug}" _xsel_jp_mod_pos)
  if(NOT _xsel_jp_mod_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_mod_bug}" "${_xsel_jp_mod_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard modulus_operator against zero/overflow")
  endif()

  if(_xsel_jp_eval_modified)
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jsonpath/token_evaluator.hpp" "${_xsel_jp_eval_hpp}")
  endif()
endif()

# Work around Clang -std=c++20 build error in jsoncons more_type_traits.hpp:
# std::is_integral<unsigned __int128>::value is false under strict ISO mode,
# selecting the fallback specialization whose 2-arg constructor is ill-formed
# for the scalar `unsigned __int128` type.
if(jsoncons_ADDED AND EXISTS "${jsoncons_SOURCE_DIR}/include/jsoncons/utility/more_type_traits.hpp")
  file(READ "${jsoncons_SOURCE_DIR}/include/jsoncons/utility/more_type_traits.hpp" _xsel_mtt_hpp)
  set(_xsel_mtt_bug
"        static constexpr T(max)() noexcept\n        {\n            return T((std::numeric_limits<uint64_t>::max)(), (std::numeric_limits<uint64_t>::max)());\n        }")
  set(_xsel_mtt_fix
"        static constexpr T(max)() noexcept\n        {\n            if constexpr (!std::is_class<T>::value)\n                return ~static_cast<T>(0);\n            else\n                return T((std::numeric_limits<uint64_t>::max)(), (std::numeric_limits<uint64_t>::max)());\n        }")
  string(FIND "${_xsel_mtt_hpp}" "${_xsel_mtt_bug}" _xsel_mtt_pos)
  if(NOT _xsel_mtt_pos EQUAL -1)
    string(REPLACE "${_xsel_mtt_bug}" "${_xsel_mtt_fix}" _xsel_mtt_hpp "${_xsel_mtt_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons/utility/more_type_traits.hpp" "${_xsel_mtt_hpp}")
    message(STATUS "Patched jsoncons more_type_traits.hpp for scalar uint128 max() under strict ISO C++")
  endif()
endif()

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
  GITHUB_REPOSITORY MateusGPe/lxml2-query
  GIT_TAG v0.3.1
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

if(XSEL_USE_EIDOS AND NOT XSEL_USE_BROWSER_DOM)
  set(_xsel_saved_module_path "${CMAKE_MODULE_PATH}")
  list(REMOVE_ITEM CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")
  CPMAddPackage(
    NAME eidos
    GITHUB_REPOSITORY MateusGPe/eidos
    GIT_TAG v0.1.2
    GIT_SHALLOW TRUE
    SYSTEM ON
    OPTIONS
      "EIDOS_BUILD_CLI OFF"
      "EIDOS_BUILD_TESTS OFF"
      "EIDOS_BUILD_BENCHMARKS OFF"
      "EIDOS_BUILD_WASM OFF"
      "EIDOS_BUILD_PYTHON OFF"
      "EIDOS_SUPPRESS_THIRD_PARTY_WARNINGS OFF")
  set(CMAKE_MODULE_PATH "${_xsel_saved_module_path}")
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
  list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
  include(Catch)
endif()

# ── WARC Dependencies ────────────────────────────────────────────────────────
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

# ── Phone Number Dependencies ────────────────────────────────────────────────
set(_XSEL_LIBPHONE_TARGET "")
if(XSEL_USE_PHONE AND XSEL_USE_LIBPHONENUMBER)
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
