add_executable(ra_relay
    src/main.cpp
)

target_link_libraries(ra_relay PRIVATE
    ra::core
    ra::proto
    ra_compiler_flags
)
