find_package(Boost 1.74 REQUIRED CONFIG)
find_package(Threads REQUIRED)

add_executable(ra_agent
        src/main.cpp
)

target_compile_definitions(ra_agent PRIVATE
        BOOST_ASIO_HEADER_ONLY
        BOOST_ASIO_NO_DEPRECATED
)

target_link_libraries(ra_agent PRIVATE
        ra::core
        ra::proto
        ra_compiler_flags
        Boost::headers
        Threads::Threads
)
