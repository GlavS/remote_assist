cmake_minimum_required(VERSION 3.22)
project(remote_assist VERSION 0.1.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(RA_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(RA_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(RA_ENABLE_TLS "Enable TLS support via OpenSSL" ON)
option(RA_BUILD_VIEWER "Build SDL2 viewer client" ON)

if (RA_ENABLE_ASAN AND RA_ENABLE_TSAN)
    message(FATAL_ERROR "RA_ENABLE_ASAN and RA_ENABLE_TSAN cannot be enabled at the same time")
endif ()

add_library(ra_compiler_flags INTERFACE)

if (MSVC)
    target_compile_options(ra_compiler_flags INTERFACE /W4 /permissive-)
else ()
    target_compile_options(ra_compiler_flags INTERFACE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
    )
endif ()

if (RA_ENABLE_ASAN)
    if (MSVC)
        target_compile_options(ra_compiler_flags INTERFACE /fsanitize=address /Zi)
    else ()
        target_compile_options(ra_compiler_flags INTERFACE
                -fsanitize=address,undefined
                -fno-omit-frame-pointer
                -g
        )
        target_link_options(ra_compiler_flags INTERFACE
                -fsanitize=address,undefined
        )
    endif ()
endif ()

if (RA_ENABLE_TSAN)
    if (MSVC)
        message(FATAL_ERROR "ThreadSanitizer is not supported on MSVC")
    else ()
        target_compile_options(ra_compiler_flags INTERFACE
                -fsanitize=thread
                -fno-omit-frame-pointer
                -g
        )
        target_link_options(ra_compiler_flags INTERFACE
                -fsanitize=thread
        )
    endif ()
endif ()

include(CTest)

add_subdirectory(proto)
add_subdirectory(core)
add_subdirectory(relay)
add_subdirectory(agent)
if (NOT WIN32 AND RA_BUILD_VIEWER)
    add_subdirectory(viewer)
endif ()
