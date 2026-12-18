if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "NL_BUILD_FUZZERS requires Clang (-fsanitize=fuzzer)")
endif()

add_executable(http_context_fuzz http_context_fuzz.cpp)
target_link_libraries(http_context_fuzz PRIVATE nl-http)
target_compile_options(http_context_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -g)
set_target_properties(http_context_fuzz PROPERTIES LINK_FLAGS "-fsanitize=fuzzer,address,undefined")
