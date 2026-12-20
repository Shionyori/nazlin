cmake_minimum_required(VERSION 3.10)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

project(nazlin)

option(NL_BUILD_TESTS "Build tests" ON)
option(NL_WARNINGS "Enable common compiler warnings" ON)
option(NL_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(NL_TSAN "Enable ThreadSanitizer" OFF)
option(NL_BUILD_FUZZERS "Build libFuzzer targets (requires Clang)" OFF)
option(NL_BUILD_BENCH "Build benchmark tools" OFF)

if(NL_SANITIZE AND NL_TSAN)
    message(FATAL_ERROR "NL_SANITIZE and NL_TSAN cannot be enabled together")
endif()

if(NL_BUILD_FUZZERS AND NL_TSAN)
    message(FATAL_ERROR "NL_BUILD_FUZZERS and NL_TSAN cannot be enabled together")
endif()

if(NL_WARNINGS)
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

if(NL_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=address,undefined")
endif()

if(NL_TSAN)
    add_compile_options(-fsanitize=thread -g)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=thread")
endif()

set(NAZLIN_INCLUDE_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/lib)

add_library(nl-base STATIC
    lib/base/logger.cpp
)
target_include_directories(nl-base PUBLIC ${NAZLIN_INCLUDE_ROOT})

add_library(nl-socket STATIC
    lib/socket/socket.cpp
)
target_link_libraries(nl-socket PUBLIC nl-base)
target_include_directories(nl-socket PUBLIC ${NAZLIN_INCLUDE_ROOT})

add_library(nl-core STATIC
    lib/core/buffer.cpp
    lib/core/channel.cpp
    lib/core/connection.cpp
    lib/core/eventloop.cpp
    lib/core/eventloopthread.cpp
    lib/core/eventloopthreadpool.cpp
    lib/core/epoll.cpp
    lib/core/timerqueue.cpp
)
target_link_libraries(nl-core PUBLIC nl-socket)
target_include_directories(nl-core PUBLIC ${NAZLIN_INCLUDE_ROOT})

add_library(nl-tcp STATIC
    lib/tcp/tcpserver.cpp
    lib/tcp/tcpclient.cpp
)
target_link_libraries(nl-tcp PUBLIC nl-core nl-socket)
target_include_directories(nl-tcp PUBLIC ${NAZLIN_INCLUDE_ROOT})

add_library(nl-udp STATIC
    lib/udp/udpserver.cpp
    lib/udp/udpclient.cpp
)
target_link_libraries(nl-udp PUBLIC nl-socket)
target_include_directories(nl-udp PUBLIC ${NAZLIN_INCLUDE_ROOT})

add_library(nl-http STATIC
    lib/http/httprequest.cpp
    lib/http/httpresponse.cpp
    lib/http/httpcontext.cpp
    lib/http/httpserver.cpp
)
target_link_libraries(nl-http PUBLIC nl-tcp nl-core)
target_include_directories(nl-http PUBLIC ${NAZLIN_INCLUDE_ROOT})

add_subdirectory(examples)

if(NL_BUILD_BENCH)
    add_subdirectory(bench)
endif()

if(NL_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

if(NL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
