find_package(Boost 1.74 REQUIRED CONFIG)
find_package(Threads REQUIRED)

if (RA_ENABLE_TLS)
    find_package(OpenSSL REQUIRED)
endif ()

add_library(ra_agent_config STATIC
        src/launch_config.cpp
)
add_library(ra::agent_config ALIAS ra_agent_config)

target_include_directories(ra_agent_config
        PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(ra_agent_config
        PUBLIC
        ra::proto
        ra_compiler_flags
)

set(RA_AGENT_SOURCES
        src/main.cpp
)

if (WIN32)
    list(APPEND RA_AGENT_SOURCES
            src/platform/windows/dxgi_capturer.cpp
            src/platform/windows/win_input_injector.cpp
    )
endif ()

add_executable(ra_agent ${RA_AGENT_SOURCES})

target_include_directories(ra_agent PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(ra_agent PRIVATE
        BOOST_ASIO_HEADER_ONLY
        BOOST_ASIO_NO_DEPRECATED
        $<$<BOOL:${RA_ENABLE_TLS}>:RA_ENABLE_TLS=1>
        $<$<NOT:$<BOOL:${RA_ENABLE_TLS}>>:RA_ENABLE_TLS=0>
)

target_link_libraries(ra_agent PRIVATE
        ra::agent_config
        ra::core
        ra::proto
        ra_compiler_flags
        Boost::headers
        Threads::Threads
        $<$<BOOL:${RA_ENABLE_TLS}>:OpenSSL::SSL>
        $<$<BOOL:${RA_ENABLE_TLS}>:OpenSSL::Crypto>
)

if (WIN32)
    target_compile_definitions(ra_agent PRIVATE
            _WIN32_WINNT=0x0A00
            WIN32_LEAN_AND_MEAN
            NOMINMAX
    )
    target_link_libraries(ra_agent PRIVATE
            d3d11
            dxgi
            gdi32
            user32
            ws2_32
            mswsock
            crypt32
    )
endif ()

if (BUILD_TESTING)
    add_executable(ra_agent_launch_tests
            tests/launch_config_tests.cpp
    )
    target_link_libraries(ra_agent_launch_tests PRIVATE
            ra::agent_config
            ra_compiler_flags
    )
    add_test(NAME ra_agent_launch_tests COMMAND ra_agent_launch_tests)
endif ()
