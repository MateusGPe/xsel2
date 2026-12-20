include(PythonTestEnv)

add_library(xsel_debug STATIC
  src/step_trace.cpp
  src/debug_steps.cpp
  src/cli_stepper.cpp
)

target_include_directories(xsel_debug PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
xsel_configure_target(xsel_debug SCOPE PUBLIC)
target_compile_definitions(xsel_debug PUBLIC XSEL_ENABLE_DEBUG_TRACE)
target_link_libraries(xsel_debug PUBLIC scraper)

if(TARGET pybind11::module)
  pybind11_add_module(_scraperpy_debug src/py_debug_module.cpp)
  xsel_configure_target(_scraperpy_debug)
  target_link_libraries(_scraperpy_debug PRIVATE xsel_debug)

  if(SKBUILD)
    install(TARGETS _scraperpy_debug LIBRARY DESTINATION scraperpy)
    install(FILES ${PROJECT_SOURCE_DIR}/scraperpy-stubs/_scraperpy_debug.pyi
            DESTINATION scraperpy)
  endif()
endif()

if(NOT DEFINED SCRAPERPY_VERSION_INFO AND NOT EMSCRIPTEN)
  find_package(Threads REQUIRED)
  add_executable(xsel2-dbg src/cli_dbg_main.cpp)
  xsel_configure_target(xsel2-dbg)
  target_link_libraries(xsel2-dbg PRIVATE xsel_debug Threads::Threads)

  if(BUILD_TESTING)
    add_executable(xsel_debug_tests
      tests/test_step_trace.cpp
      tests/test_debug_steps.cpp
    )
    xsel_configure_target(xsel_debug_tests)
    target_link_libraries(xsel_debug_tests PRIVATE xsel_debug Catch2::Catch2WithMain)
    catch_discover_tests(xsel_debug_tests)

    find_program(UV_EXECUTABLE uv)
    if(UV_EXECUTABLE AND Python_EXECUTABLE)
      add_test(
        NAME cli_dbg_pytest
        COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
                pytest ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_dbg.py -v)
      set_tests_properties(cli_dbg_pytest PROPERTIES
        ENVIRONMENT "XSEL_DBG_BIN=$<TARGET_FILE:xsel2-dbg>")

      if(TARGET _scraperpy_debug)
        if(WIN32)
          set(_xsel_dbg_py_path "$<TARGET_FILE_DIR:_scraperpy_debug>\\;$<TARGET_FILE_DIR:_scraperpy>\\;${PROJECT_SOURCE_DIR}")
        else()
          set(_xsel_dbg_py_path "$<TARGET_FILE_DIR:_scraperpy_debug>:$<TARGET_FILE_DIR:_scraperpy>:${PROJECT_SOURCE_DIR}")
        endif()
        set(_xsel_dbg_py_env "PYTHONPATH=${_xsel_dbg_py_path}")
        xsel_get_asan_python_env(_xsel_dbg_asan_env)
        if(_xsel_dbg_asan_env)
          list(APPEND _xsel_dbg_py_env ${_xsel_dbg_asan_env})
        endif()
        xsel_get_sanitizer_python_preload(_xsel_dbg_san_preload)
        if(_xsel_dbg_san_preload)
          add_test(
            NAME py_debug_pytest
            COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
                    sh -c "LD_PRELOAD=${_xsel_dbg_san_preload} exec python -m pytest \"$@\"" _
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_py_debug.py -v)
        else()
          add_test(
            NAME py_debug_pytest
            COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
                    pytest ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_py_debug.py -v)
        endif()
        set_tests_properties(py_debug_pytest PROPERTIES
          ENVIRONMENT "${_xsel_dbg_py_env}")
      endif()
    endif()
  endif()
endif()
