cmake_minimum_required(VERSION 3.20)
project(quarkstar LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Strict FP and warnings policy (AGENTS.md §5.2, §5.7).
add_library(qs_runtime STATIC
    runtime/c/qs_runtime.c
    runtime/c/qs_crash.c
)
target_include_directories(qs_runtime PUBLIC runtime/c)

if(MSVC)
    target_compile_options(qs_runtime PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_runtime PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_runtime PRIVATE
        -Wall -Wextra -Wpedantic -Werror
        -ffp-contract=off -fno-fast-math
    )
endif()

add_executable(qs-symbolize runtime/c/qs_symbolize_main.c)
target_link_libraries(qs-symbolize PRIVATE qs_runtime)
if(MSVC)
    target_compile_definitions(qs-symbolize PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs-symbolize PRIVATE -Wall -Wextra -Werror)
endif()

enable_testing()
add_executable(qs_runtime_tests tests/c/test_runtime.c)
target_link_libraries(qs_runtime_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_runtime_tests PRIVATE /W4 /fp:precise)
else()
    target_compile_options(qs_runtime_tests PRIVATE
        -Wall -Wextra -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(
    NAME qs_runtime_tests
    COMMAND qs_runtime_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/c/sample_map.txt
)
