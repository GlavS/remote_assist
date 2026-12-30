find_package(PkgConfig REQUIRED)
pkg_check_modules(LZ4 REQUIRED IMPORTED_TARGET liblz4)
pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg)

add_library(ra_core STATIC
        src/jpeg_codec.cpp
        src/lz4_codec.cpp
)
add_library(ra::core ALIAS ra_core)

target_include_directories(ra_core
        PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(ra_core PUBLIC cxx_std_20)

target_link_libraries(ra_core
        PUBLIC
        ra_compiler_flags
        PRIVATE
        PkgConfig::LZ4
        PkgConfig::TURBOJPEG
)

if (BUILD_TESTING)
    add_executable(ra_core_tests
            tests/core_tests.cpp
    )
    target_link_libraries(ra_core_tests
            PRIVATE
            ra::core
            ra_compiler_flags
    )
    add_test(NAME ra_core_tests COMMAND ra_core_tests)
endif ()
