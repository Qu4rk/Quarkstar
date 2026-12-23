cmake_minimum_required(VERSION 3.20)
project(quarkstar LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Strict C11 hides POSIX declarations (strdup, nanosleep, strcasecmp, ...) on
# glibc with -Werror=implicit-function-declaration. Declare the POSIX surface
# explicitly so the same sources build on macOS, Linux and MinGW.
if(NOT MSVC)
    add_compile_definitions(_POSIX_C_SOURCE=200809L)
endif()

# Strict FP and warnings policy (AGENTS.md §5.2, §5.7).
add_library(qs_runtime STATIC
    runtime/c/qs_runtime.c
    runtime/c/qs_runtime_neon.c
    runtime/c/qs_crash.c
    runtime/c/qs_loader.c
    runtime/c/qs_sjlj.c
    runtime/c/qs_heap.c
    runtime/c/qs_objc.c
    runtime/c/qs_objc_bridge.c
    runtime/c/qs_cxx.c
    runtime/c/qs_vfs.c
    runtime/c/qs_foundation.c
    runtime/c/qs_libc.c
    runtime/c/qs_libc_extra.c
    runtime/c/qs_platform_extra.c
    runtime/c/qs_threads.c
    runtime/c/qs_gcd.c
    runtime/c/qs_services.c
    runtime/c/qs_gles.c
    runtime/c/qs_gles_real.c
    runtime/c/qs_texture_cache.c
    runtime/c/qs_angle.c
    runtime/c/qs_hooks.c
    runtime/c/qs_glsl.c
    runtime/c/qs_softgles.c
    runtime/c/qs_audio.c
    runtime/c/qs_audio_device.c
    runtime/c/qs_wasapi.c
    runtime/c/qs_texture.c
    runtime/c/qs_shader.c
    runtime/c/qs_save.c
    runtime/c/qs_adapt.c
    runtime/c/qs_input.c
    runtime/c/qs_mixer.c
    runtime/c/qs_video.c
    runtime/c/qs_media.c
    runtime/c/qs_media_backend.c
    runtime/c/qs_media_win.c
    runtime/c/qs_exec.c
    runtime/c/qs_host.c
    runtime/c/qs_host_sdl.c
)
target_include_directories(qs_runtime PUBLIC runtime/c)
find_package(Threads REQUIRED)

if(MSVC)
    target_compile_options(qs_runtime PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_runtime PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_runtime PRIVATE
        -Wall -Wextra -Wpedantic -Werror
        -ffp-contract=off -fno-fast-math
    )
    target_link_libraries(qs_runtime PUBLIC m)
endif()
target_link_libraries(qs_runtime PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(qs_runtime PUBLIC ole32 uuid mmdevapi mfplat mfreadwrite mfuuid)
endif()
if(NOT MSVC AND NOT APPLE)
    target_link_libraries(qs_runtime PUBLIC ${CMAKE_DL_LIBS})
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

add_executable(qs_loader_tests tests/c/test_loader.c)
target_link_libraries(qs_loader_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_loader_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_loader_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_loader_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_loader_tests COMMAND qs_loader_tests)

add_executable(qs_exec_tests tests/c/test_exec.c)
target_link_libraries(qs_exec_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_exec_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_exec_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_exec_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_exec_tests COMMAND qs_exec_tests)

add_executable(qs_vfs_tests tests/c/test_vfs.c)
target_link_libraries(qs_vfs_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_vfs_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_vfs_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_vfs_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_vfs_tests COMMAND qs_vfs_tests)

add_executable(qs_foundation_tests tests/c/test_foundation.c)
target_link_libraries(qs_foundation_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_foundation_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_foundation_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_foundation_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_foundation_tests COMMAND qs_foundation_tests)

add_executable(qs_libc_tests tests/c/test_libc.c)
target_link_libraries(qs_libc_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_libc_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_libc_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_libc_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_libc_tests COMMAND qs_libc_tests)

add_executable(qs_gcd_tests tests/c/test_gcd.c)
target_link_libraries(qs_gcd_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_gcd_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_gcd_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_gcd_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_gcd_tests COMMAND qs_gcd_tests)

add_executable(qs_services_tests tests/c/test_services.c)
target_link_libraries(qs_services_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_services_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_services_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_services_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_services_tests COMMAND qs_services_tests)

add_executable(qs_import_surface_tests tests/c/test_import_surface.c)
target_link_libraries(qs_import_surface_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_import_surface_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_import_surface_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_import_surface_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_import_surface_tests COMMAND qs_import_surface_tests)

add_executable(qs_host_tests tests/c/test_host.c)
target_link_libraries(qs_host_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_host_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_host_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_host_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_host_tests COMMAND qs_host_tests)

add_executable(qs_gles_tests tests/c/test_gles.c)
target_link_libraries(qs_gles_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_gles_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_gles_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_gles_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_gles_tests COMMAND qs_gles_tests)

add_executable(qs_gles_angle_tests tests/c/test_gles_angle.c)
target_link_libraries(qs_gles_angle_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_gles_angle_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_gles_angle_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_gles_angle_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_gles_angle_tests COMMAND qs_gles_angle_tests)

add_executable(qs_audio_tests tests/c/test_audio.c)
target_link_libraries(qs_audio_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_audio_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_audio_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_audio_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_audio_tests COMMAND qs_audio_tests)

add_executable(qs_phase6_tests tests/c/test_phase6.c)
target_link_libraries(qs_phase6_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_phase6_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_phase6_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_phase6_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_phase6_tests COMMAND qs_phase6_tests)

add_executable(qs_softgles_tests tests/c/test_softgles.c)
target_link_libraries(qs_softgles_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_softgles_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_softgles_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_softgles_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_softgles_tests COMMAND qs_softgles_tests)

add_executable(qs_host_sdl_tests tests/c/test_host_sdl.c)
target_link_libraries(qs_host_sdl_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_host_sdl_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_host_sdl_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_host_sdl_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_host_sdl_tests COMMAND qs_host_sdl_tests)

add_executable(qs_media_win_tests tests/c/test_media_win.c)
target_link_libraries(qs_media_win_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_media_win_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_media_win_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_media_win_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_media_win_tests COMMAND qs_media_win_tests)

add_executable(qs_video_tests tests/c/test_video.c)
target_link_libraries(qs_video_tests PRIVATE qs_runtime)
if(MSVC)
    target_compile_options(qs_video_tests PRIVATE /W4 /fp:precise)
    target_compile_definitions(qs_video_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qs_video_tests PRIVATE
        -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math
    )
endif()
add_test(NAME qs_video_tests COMMAND qs_video_tests)
