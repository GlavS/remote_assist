add_library(ra_proto STATIC
        src/frame.cpp
        src/messages.cpp
)
add_library(ra::proto ALIAS ra_proto)

target_include_directories(ra_proto
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(ra_proto
        PUBLIC
        ra::core
        ra_compiler_flags
)

if (BUILD_TESTING)
    add_executable(ra_proto_tests
            tests/proto_tests.cpp
    )
    target_link_libraries(ra_proto_tests
            PRIVATE
            ra::proto
            ra_compiler_flags
    )
    add_test(NAME ra_proto_tests COMMAND ra_proto_tests)
endif ()
