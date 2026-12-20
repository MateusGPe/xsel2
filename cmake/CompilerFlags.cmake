# ── Compiler Flags & Target Helpers ──────────────────────────────────────────
set(XSEL_WARN_FLAGS
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Release>>>:-D_GLIBCXX_ASSERTIONS>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /external:W0 /utf-8>
  $<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3>)

# MSan requires all linked C/C++ code (including CPM dependencies under _deps/)
# to be instrumented; CompilerFlags.cmake is included before Dependencies.cmake.
if(_XSEL_ACTIVE_SANITIZER STREQUAL "msan" AND NOT EMSCRIPTEN AND NOT MSVC)
  add_compile_options(
    -fsanitize=memory
    -fsanitize-memory-track-origins=2
    -O1
    -fno-omit-frame-pointer
    -fno-optimize-sibling-calls)
  add_link_options(-fsanitize=memory)
  if(XSEL_MSAN_LIBCXX_PREFIX AND EXISTS "${XSEL_MSAN_LIBCXX_PREFIX}/lib/libc++.a")
    message(STATUS "MSan: using instrumented libc++ from ${XSEL_MSAN_LIBCXX_PREFIX}")
    add_compile_options(
      "$<$<COMPILE_LANGUAGE:CXX>:-nostdinc++>"
      "$<$<COMPILE_LANGUAGE:CXX>:-isystem>"
      "$<$<COMPILE_LANGUAGE:CXX>:${XSEL_MSAN_LIBCXX_PREFIX}/include/c++/v1>")
    add_link_options(-nostdlib++)
    set(CMAKE_CXX_STANDARD_LIBRARIES
      "${CMAKE_CXX_STANDARD_LIBRARIES} \"${XSEL_MSAN_LIBCXX_PREFIX}/lib/libc++.a\" \"${XSEL_MSAN_LIBCXX_PREFIX}/lib/libc++abi.a\"")
  endif()
endif()

function(_xsel_apply_sanitizer_flags target)
  if(_XSEL_ACTIVE_SANITIZER STREQUAL "off" OR EMSCRIPTEN)
    return()
  endif()
  if(MSVC)
    if(_XSEL_ACTIVE_SANITIZER STREQUAL "asan")
      target_compile_options(${target} PRIVATE /fsanitize=address)
    endif()
    return()
  endif()
  set(_xsel_san_common_flags -O1 -fno-omit-frame-pointer -fno-optimize-sibling-calls)
  if(_XSEL_ACTIVE_SANITIZER STREQUAL "asan")
    target_compile_options(${target} PRIVATE
      -fsanitize=address,undefined,pointer-compare,pointer-subtract
      ${_xsel_san_common_flags})
    target_compile_definitions(${target} PRIVATE NDEBUG_SANITIZER)
    target_link_options(${target} PRIVATE
      -fsanitize=address,undefined,pointer-compare,pointer-subtract)
  elseif(_XSEL_ACTIVE_SANITIZER STREQUAL "ubsan")
    target_compile_options(${target} PRIVATE
      -fsanitize=undefined
      ${_xsel_san_common_flags})
    target_link_options(${target} PRIVATE -fsanitize=undefined)
  elseif(_XSEL_ACTIVE_SANITIZER STREQUAL "ubsan-strict")
    # Keep extra checks (nullability/implicit-conversion/bounds) recoverable when
    # UBSAN_OPTIONS=halt_on_error=0 so a single run collects all findings.
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      set(_xsel_ubsan_ignorelist "${CMAKE_SOURCE_DIR}/cmake/ubsan_strict_ignorelist.txt")
      target_compile_options(${target} PRIVATE
        -fsanitize=undefined,nullability,implicit-conversion,bounds
        -fno-sanitize-recover=undefined
        -fsanitize-ignorelist=${_xsel_ubsan_ignorelist}
        ${_xsel_san_common_flags})
      target_link_options(${target} PRIVATE
        -fsanitize=undefined,nullability,implicit-conversion,bounds)
    else()
      target_compile_options(${target} PRIVATE
        -fsanitize=undefined,bounds-strict
        -fno-sanitize-recover=undefined
        ${_xsel_san_common_flags})
      target_link_options(${target} PRIVATE
        -fsanitize=undefined,bounds-strict)
    endif()
  elseif(_XSEL_ACTIVE_SANITIZER STREQUAL "tsan")
    target_compile_options(${target} PRIVATE
      -fsanitize=thread
      ${_xsel_san_common_flags})
    target_link_options(${target} PRIVATE -fsanitize=thread)
  elseif(_XSEL_ACTIVE_SANITIZER STREQUAL "msan")
    # Applied globally above so CPM dependencies under _deps/ are also instrumented.
    return()
  endif()
endfunction()

function(xsel_configure_target target)
  cmake_parse_arguments(ARG "" "SCOPE" "" ${ARGN})
  if(NOT ARG_SCOPE)
    set(ARG_SCOPE PRIVATE)
  endif()
  target_compile_features(${target} ${ARG_SCOPE} cxx_std_20)
  target_compile_options(${target} PRIVATE ${XSEL_WARN_FLAGS})
  _xsel_apply_sanitizer_flags(${target})
  if(XSEL_FUZZ_WITH_LIBFUZZER AND NOT EMSCRIPTEN AND NOT MSVC)
    if(ENABLE_FUZZING)
      target_compile_options(${target} PRIVATE -g -O1 -fno-omit-frame-pointer -fsanitize=fuzzer-no-link)
    else()
      target_compile_options(${target} PRIVATE -fsanitize=fuzzer-no-link)
    endif()
  endif()
  if(XSEL_COVERAGE AND NOT MSVC AND NOT EMSCRIPTEN)
    target_compile_options(${target} PRIVATE --coverage -O0 -g)
    target_link_options(${target} PRIVATE --coverage)
  endif()
endfunction()

# ── Suppress compiler warnings on third-party targets (opt-in) ───────────────
function(_xsel_suppress_warnings_in_dir dir)
  get_property(_src_dir DIRECTORY "${dir}" PROPERTY SOURCE_DIR)
  cmake_path(IS_PREFIX PROJECT_SOURCE_DIR "${_src_dir}" NORMALIZE _in_repo)
  cmake_path(IS_PREFIX PROJECT_BINARY_DIR "${_src_dir}" NORMALIZE _in_build)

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

function(xsel_suppress_third_party_warnings)
  get_property(_xsel_dep_subdirs DIRECTORY "${PROJECT_SOURCE_DIR}" PROPERTY SUBDIRECTORIES)
  foreach(_xsel_dep_subdir IN LISTS _xsel_dep_subdirs)
    _xsel_suppress_warnings_in_dir("${_xsel_dep_subdir}")
  endforeach()
endfunction()
