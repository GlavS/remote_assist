add_library(ra_core INTERFACE)
add_library(ra::core ALIAS ra_core)

target_include_directories(ra_core INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(ra_core INTERFACE cxx_std_20)

target_link_libraries(ra_core INTERFACE
        ra_compiler_flags
)
