# ── ASan Python Test Environment Helper ──────────────────────────────────────
function(xsel_get_asan_python_env out_var)
  set(_env "")
  if(NOT WIN32 AND (CMAKE_CXX_FLAGS MATCHES "-fsanitize=address" OR CMAKE_C_FLAGS MATCHES "-fsanitize=address" OR _XSEL_ACTIVE_SANITIZER STREQUAL "asan"))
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
      set(_env "LD_PRELOAD=${_asan_rt_path}" "ASAN_OPTIONS=detect_leaks=0")
    endif()
  endif()
  set(${out_var} "${_env}" PARENT_SCOPE)
endfunction()
