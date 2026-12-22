add_library(ra_proto INTERFACE)
add_library(ra::proto ALIAS ra_proto)

target_link_libraries(ra_proto INTERFACE ra_compiler_flags)
