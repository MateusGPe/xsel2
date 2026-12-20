include(PythonTestEnv)

file(GLOB_RECURSE XSEL_CPP_TEST_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
list(FILTER XSEL_CPP_TEST_SOURCES EXCLUDE REGEX
  ".*/tests/fuzz/.*\\.cpp$")
if(NOT XSEL_USE_QUICKJS)
  list(FILTER XSEL_CPP_TEST_SOURCES EXCLUDE REGEX
    ".*/tests/steps/(test_browser_shims|test_dom_mut|test_js_debug|test_quickjs_session|test_steps_quickjs)\\.cpp$")
endif()
if(NOT XSEL_USE_EIDOS)
  list(FILTER XSEL_CPP_TEST_SOURCES EXCLUDE REGEX
    ".*/tests/steps/test_eidos_steps\\.cpp$")
endif()

add_executable(xsel_tests ${XSEL_CPP_TEST_SOURCES})
xsel_configure_target(xsel_tests)
target_link_libraries(xsel_tests PRIVATE scraper Catch2::Catch2WithMain)
if(XSEL_USE_WARC)
  target_link_libraries(xsel_tests PRIVATE xsel_warc)
  target_compile_definitions(xsel_tests PRIVATE XSEL_USE_WARC)
endif()

catch_discover_tests(xsel_tests)

add_test(
  NAME cli_integration_tests
  COMMAND ${CMAKE_COMMAND}
    -DXSEL_BIN=$<TARGET_FILE:xsel2>
    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/run_cli_tests.cmake)

find_program(UV_EXECUTABLE uv)
if(UV_EXECUTABLE AND Python_EXECUTABLE)
  if(WIN32)
    set(_xsel_py_path "$<TARGET_FILE_DIR:_scraperpy>\\;${PROJECT_SOURCE_DIR}")
  else()
    set(_xsel_py_path "$<TARGET_FILE_DIR:_scraperpy>:${PROJECT_SOURCE_DIR}")
  endif()
  xsel_get_sanitizer_python_preload(_xsel_san_preload)
  if(_xsel_san_preload)
    add_test(
      NAME python_pytest
      COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
              sh -c "LD_PRELOAD=${_xsel_san_preload} exec python -m pytest \"$@\"" _
              ${CMAKE_CURRENT_SOURCE_DIR}/python -v)
  else()
    add_test(
      NAME python_pytest
      COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
              pytest ${CMAKE_CURRENT_SOURCE_DIR}/python -v)
  endif()
  set(_xsel_py_env "PYTHONPATH=${_xsel_py_path}")
  xsel_get_asan_python_env(_xsel_asan_py_env)
  if(_xsel_asan_py_env)
    list(APPEND _xsel_py_env ${_xsel_asan_py_env})
  endif()
  set_tests_properties(python_pytest PROPERTIES
    ENVIRONMENT "${_xsel_py_env}")

  add_test(
    NAME cli_pytest
    COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
            pytest ${CMAKE_CURRENT_SOURCE_DIR}/test_cli.py -v)
  set_tests_properties(cli_pytest PROPERTIES
    ENVIRONMENT "XSEL_BIN=$<TARGET_FILE:xsel2>;XSEL_SOURCE_DIR=${PROJECT_SOURCE_DIR}")
endif()

if(XSEL_BUILD_FUZZERS)
  add_subdirectory(fuzz)
endif()
