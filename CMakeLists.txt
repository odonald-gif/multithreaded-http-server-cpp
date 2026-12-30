cmake_minimum_required(VERSION 3.20)
project(multithreaded_http_server_cpp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)

option(HS_WERROR "Treat compiler warnings as errors" OFF)
set(HS_SANITIZE "" CACHE STRING "Sanitizer mode: empty, address, or thread")
set_property(CACHE HS_SANITIZE PROPERTY STRINGS "" "address" "thread")
option(HS_BUILD_TESTS "Build tests" ON)

if(NOT (HS_SANITIZE STREQUAL "" OR HS_SANITIZE STREQUAL "address" OR HS_SANITIZE STREQUAL "thread"))
    message(FATAL_ERROR "Invalid HS_SANITIZE='${HS_SANITIZE}'. Expected '', 'address', or 'thread'.")
endif()

add_library(hs_options INTERFACE)
target_compile_options(hs_options INTERFACE -Wall -Wextra -Wpedantic)

if(HS_WERROR)
    target_compile_options(hs_options INTERFACE -Werror)
endif()

if(HS_SANITIZE STREQUAL "address")
    target_compile_options(hs_options INTERFACE
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
        -fno-sanitize-recover=all
    )
    target_link_options(hs_options INTERFACE
        -fsanitize=address,undefined
        -fno-sanitize-recover=all
    )
elseif(HS_SANITIZE STREQUAL "thread")
    target_compile_options(hs_options INTERFACE
        -fsanitize=thread
        -fno-omit-frame-pointer
    )
    target_link_options(hs_options INTERFACE
        -fsanitize=thread
    )
endif()

file(GLOB_RECURSE HS_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(REMOVE_ITEM HS_CORE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")

add_library(hs_core STATIC ${HS_CORE_SOURCES})
target_include_directories(hs_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(hs_core PUBLIC Threads::Threads hs_options)
target_compile_definitions(hs_core PUBLIC HS_VERSION="${PROJECT_VERSION}")

add_executable(http_server "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
target_link_libraries(http_server PRIVATE hs_core)

if(HS_BUILD_TESTS)
    enable_testing()

    set(HS_TEST_LAUNCHER "")
    if(HS_SANITIZE STREQUAL "thread" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        find_program(HS_SETARCH_EXECUTABLE setarch)
        if(HS_SETARCH_EXECUTABLE)
            # GCC 13 libtsan fails on Linux kernels with high ASLR entropy (mmap_rnd_bits=32)
            # unless ADDR_NO_RANDOMIZE is set (matching Clang 18 libtsan's built-in behavior).
            set(HS_TEST_LAUNCHER "${HS_SETARCH_EXECUTABLE}" "${CMAKE_SYSTEM_PROCESSOR}" "-R")
        endif()
    endif()

    function(hs_add_cpp_test test_src label timeout_sec)
        get_filename_component(test_name "${test_src}" NAME_WE)
        add_executable(${test_name}
            "${test_src}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/test_main.cpp"
        )
        target_include_directories(${test_name} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/support"
        )
        target_link_libraries(${test_name} PRIVATE hs_core)
        add_test(NAME ${test_name} COMMAND ${HS_TEST_LAUNCHER} "$<TARGET_FILE:${test_name}>")
        set_tests_properties(${test_name} PROPERTIES
            LABELS "${label}"
            TIMEOUT ${timeout_sec}
        )
    endfunction()

    file(GLOB HS_UNIT_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/*_test.cpp")
    foreach(test_src IN LISTS HS_UNIT_TESTS)
        hs_add_cpp_test("${test_src}" "unit" 60)
    endforeach()

    file(GLOB HS_INTEGRATION_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/*_test.cpp")
    foreach(test_src IN LISTS HS_INTEGRATION_TESTS)
        hs_add_cpp_test("${test_src}" "integration" 120)
    endforeach()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    file(GLOB HS_E2E_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/*_test.py")
    if(Python3_FOUND)
        foreach(test_script IN LISTS HS_E2E_TESTS)
            get_filename_component(test_name "${test_script}" NAME_WE)
            add_test(NAME ${test_name}
                COMMAND ${HS_TEST_LAUNCHER} "$<TARGET_FILE:Python3::Interpreter>" "${test_script}" --binary "$<TARGET_FILE:http_server>"
            )
            set_tests_properties(${test_name} PROPERTIES
                LABELS "e2e"
                TIMEOUT 120
            )
        endforeach()
    endif()
endif()
