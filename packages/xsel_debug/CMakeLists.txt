add_library(xsel_debug STATIC
  src/step_trace.cpp
  src/debug_steps.cpp
  src/cli_stepper.cpp
)

target_include_directories(xsel_debug PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_features(xsel_debug PUBLIC cxx_std_20)
target_compile_options(xsel_debug PRIVATE ${XSEL_WARN_FLAGS})
target_compile_definitions(xsel_debug PUBLIC XSEL_ENABLE_DEBUG_TRACE)
target_link_libraries(xsel_debug PUBLIC scraper)

if(TARGET pybind11::module)
  pybind11_add_module(_scraperpy_debug src/py_debug_module.cpp)
  target_compile_features(_scraperpy_debug PRIVATE cxx_std_20)
  target_compile_options(_scraperpy_debug PRIVATE ${XSEL_WARN_FLAGS})
  target_link_libraries(_scraperpy_debug PRIVATE xsel_debug)

  if(SKBUILD)
    install(TARGETS _scraperpy_debug LIBRARY DESTINATION scraperpy)
    install(FILES ${CMAKE_SOURCE_DIR}/scraperpy-stubs/_scraperpy_debug.pyi
            DESTINATION scraperpy)
  endif()
endif()

if(NOT DEFINED SCRAPERPY_VERSION_INFO AND NOT EMSCRIPTEN)
  find_package(Threads REQUIRED)
  add_executable(xsel2-dbg src/cli_dbg_main.cpp)
  target_compile_features(xsel2-dbg PRIVATE cxx_std_20)
  target_compile_options(xsel2-dbg PRIVATE ${XSEL_WARN_FLAGS})
  target_link_libraries(xsel2-dbg PRIVATE xsel_debug Threads::Threads)

  if(BUILD_TESTING)
    add_executable(xsel_debug_tests
      tests/test_step_trace.cpp
      tests/test_debug_steps.cpp
    )
    target_compile_features(xsel_debug_tests PRIVATE cxx_std_20)
    target_compile_options(xsel_debug_tests PRIVATE ${XSEL_WARN_FLAGS})
    target_link_libraries(xsel_debug_tests PRIVATE xsel_debug Catch2::Catch2WithMain)
    catch_discover_tests(xsel_debug_tests)

    if(UV_EXECUTABLE AND Python_EXECUTABLE)
      add_test(
        NAME cli_dbg_pytest
        COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
                pytest ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_dbg.py -v)
      set_tests_properties(cli_dbg_pytest PROPERTIES
        ENVIRONMENT "XSEL_DBG_BIN=$<TARGET_FILE:xsel2-dbg>")

      if(TARGET _scraperpy_debug)
        if(WIN32)
          set(_xsel_dbg_py_path "$<TARGET_FILE_DIR:_scraperpy_debug>\\;$<TARGET_FILE_DIR:_scraperpy>\\;${CMAKE_SOURCE_DIR}")
        else()
          set(_xsel_dbg_py_path "$<TARGET_FILE_DIR:_scraperpy_debug>:$<TARGET_FILE_DIR:_scraperpy>:${CMAKE_SOURCE_DIR}")
        endif()
        set(_xsel_dbg_py_env "PYTHONPATH=${_xsel_dbg_py_path}")
        if(_xsel_asan_py_env)
          list(APPEND _xsel_dbg_py_env ${_xsel_asan_py_env})
        endif()
        add_test(
          NAME py_debug_pytest
          COMMAND ${UV_EXECUTABLE} run --no-project --with pytest --python ${Python_EXECUTABLE}
                  pytest ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_py_debug.py -v)
        set_tests_properties(py_debug_pytest PROPERTIES
          ENVIRONMENT "${_xsel_dbg_py_env}")
      endif()
    endif()
  endif()
endif()
