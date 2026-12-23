find_package(Boost 1.74 REQUIRED CONFIG)
find_package(Threads REQUIRED)
if (RA_ENABLE_TLS)
    find_package(OpenSSL REQUIRED)
endif ()

add_library(ra_relay_lib STATIC
        src/rate_limiter.cpp
        src/relay_cli.cpp
        src/session_registry.cpp
        src/relay_server.cpp
        src/token_http_server.cpp
)
add_library(ra::relay_lib ALIAS ra_relay_lib)

target_include_directories(ra_relay_lib
        PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(ra_relay_lib
        PUBLIC
        BOOST_ASIO_HEADER_ONLY
        BOOST_ASIO_NO_DEPRECATED
        $<$<BOOL:${RA_ENABLE_TLS}>:RA_ENABLE_TLS=1>
        $<$<NOT:$<BOOL:${RA_ENABLE_TLS}>>:RA_ENABLE_TLS=0>
)

target_link_libraries(ra_relay_lib
        PUBLIC
        ra::core
        ra::proto
        Boost::headers
        Threads::Threads
        $<$<BOOL:${RA_ENABLE_TLS}>:OpenSSL::SSL>
        $<$<BOOL:${RA_ENABLE_TLS}>:OpenSSL::Crypto>
        PRIVATE
        ra_compiler_flags
)

add_executable(ra_relay
        src/main.cpp
)

target_link_libraries(ra_relay
        PRIVATE
        ra::relay_lib
        ra_compiler_flags
)

if (BUILD_TESTING)
    add_executable(ra_relay_tests
            tests/relay_tests.cpp
    )
    target_link_libraries(ra_relay_tests
            PRIVATE
            ra::relay_lib
            ra_compiler_flags
    )
    add_test(NAME ra_relay_tests COMMAND ra_relay_tests)

    add_executable(ra_token_http_tests
            tests/token_http_tests.cpp
    )
    target_link_libraries(ra_token_http_tests
            PRIVATE
            ra::relay_lib
            ra_compiler_flags
    )
    add_test(NAME ra_token_http_tests COMMAND ra_token_http_tests)

    add_executable(ra_relay_edge_tests
            tests/relay_edge_tests.cpp
    )
    target_link_libraries(ra_relay_edge_tests
            PRIVATE
            ra::relay_lib
            ra_compiler_flags
    )
    add_test(NAME ra_relay_edge_tests COMMAND ra_relay_edge_tests)

    add_executable(ra_security_tests
            tests/security_tests.cpp
    )
    target_link_libraries(ra_security_tests
            PRIVATE
            ra::relay_lib
            ra_compiler_flags
    )
    add_test(NAME ra_security_tests COMMAND ra_security_tests)
endif ()
