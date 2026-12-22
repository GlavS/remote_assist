add_executable(ra_viewer
        src/main.cpp
)

target_link_libraries(ra_viewer PRIVATE
        ra::core
        ra::proto
        ra_compiler_flags
)
