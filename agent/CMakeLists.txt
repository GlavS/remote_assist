add_executable(ra_agent
        src/main.cpp
)

target_include_directories(ra_agent PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(ra_agent PRIVATE
        ra::core
        ra::proto
        ra_compiler_flags
)
