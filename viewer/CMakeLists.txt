find_package(Boost 1.74 REQUIRED CONFIG)
find_package(Threads REQUIRED)
find_package(SDL2 REQUIRED)

if (RA_ENABLE_TLS)
    find_package(OpenSSL REQUIRED)
endif ()

add_library(ra_viewer_viewport INTERFACE)
add_library(ra::viewer_viewport ALIAS ra_viewer_viewport)
target_include_directories(ra_viewer_viewport INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(ra_viewer_viewport INTERFACE
        ra_compiler_flags
)

add_executable(ra_viewer
        src/main.cpp
        src/network_client.cpp
        src/frame_renderer.cpp
)

target_compile_definitions(ra_viewer PRIVATE
        BOOST_ASIO_HEADER_ONLY
        BOOST_ASIO_NO_DEPRECATED
        $<$<BOOL:${RA_ENABLE_TLS}>:RA_ENABLE_TLS=1>
        $<$<NOT:$<BOOL:${RA_ENABLE_TLS}>>:RA_ENABLE_TLS=0>
)

if (SDL2_INCLUDE_DIRS)
    target_include_directories(ra_viewer SYSTEM PRIVATE ${SDL2_INCLUDE_DIRS})
elseif (EXISTS "/usr/include/SDL2/SDL.h")
    target_include_directories(ra_viewer SYSTEM PRIVATE "/usr/include/SDL2")
endif ()

target_link_libraries(ra_viewer PRIVATE
        ra::core
        ra::proto
        ra::viewer_viewport
        ra_compiler_flags
        Boost::headers
        Threads::Threads
        SDL2::SDL2
        $<$<BOOL:${RA_ENABLE_TLS}>:OpenSSL::SSL>
        $<$<BOOL:${RA_ENABLE_TLS}>:OpenSSL::Crypto>
)

if (BUILD_TESTING)
    add_executable(ra_viewer_viewport_test
            tests/viewport_test.cpp
    )
    target_link_libraries(ra_viewer_viewport_test PRIVATE
            ra::viewer_viewport
            ra_compiler_flags
    )
    add_test(NAME ra_viewer_viewport_test COMMAND ra_viewer_viewport_test)
endif ()