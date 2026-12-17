cmake_minimum_required(VERSION 3.10)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

project(network-learn)

option(NL_BUILD_TESTS "Build tests" ON)
option(NL_WARNINGS "Enable common compiler warnings" ON)
option(NL_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(NL_TSAN "Enable ThreadSanitizer" OFF)

if(NL_SANITIZE AND NL_TSAN)
    message(FATAL_ERROR "NL_SANITIZE and NL_TSAN cannot be enabled together")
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

set(NL_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/lib
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/base
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/core
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/socket
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/tcp
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/udp
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/http
)

add_library(nl-base STATIC
    lib/base/logger.cpp
)
target_include_directories(nl-base PUBLIC ${NL_INCLUDE_DIRS})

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
target_include_directories(nl-core PUBLIC ${NL_INCLUDE_DIRS})

add_library(nl-socket STATIC
    lib/socket/socket.cpp
)
target_link_libraries(nl-socket PUBLIC nl-base)
target_include_directories(nl-socket PUBLIC ${NL_INCLUDE_DIRS})

# nl-core 的 Connection 直接调用 Socket，必须显式声明依赖
target_link_libraries(nl-core PUBLIC nl-socket)

add_library(nl-tcp STATIC
    lib/tcp/tcpserver.cpp
    lib/tcp/tcpclient.cpp
)
target_link_libraries(nl-tcp PRIVATE nl-core nl-socket)
target_include_directories(nl-tcp PUBLIC ${NL_INCLUDE_DIRS})

add_library(nl-udp STATIC
    lib/udp/udpserver.cpp
    lib/udp/udpclient.cpp    
)
target_link_libraries(nl-udp PRIVATE nl-socket)
target_include_directories(nl-udp PUBLIC ${NL_INCLUDE_DIRS})

add_library(nl-http STATIC
    lib/http/httprequest.cpp
    lib/http/httpresponse.cpp
    lib/http/httpcontext.cpp
    lib/http/httpserver.cpp
)
target_link_libraries(nl-http PRIVATE nl-core nl-tcp)
target_include_directories(nl-http PUBLIC ${NL_INCLUDE_DIRS})

add_executable(raw-socket-tcpserver examples/tcp/raw/server.cpp)
add_executable(raw-socket-tcpclient examples/tcp/raw/client.cpp)
add_executable(raw-socket-udpserver examples/udp/raw/server.cpp)
add_executable(raw-socket-udpclient examples/udp/raw/client.cpp)

add_executable(tcpserver examples/tcp/wrapper/server.cpp)
target_link_libraries(tcpserver PRIVATE nl-tcp)

add_executable(tcpclient examples/tcp/wrapper/client.cpp)
target_link_libraries(tcpclient PRIVATE nl-tcp)

add_executable(udpserver examples/udp/wrapper/server.cpp)
target_link_libraries(udpserver PRIVATE nl-udp)

add_executable(udpclient examples/udp/wrapper/client.cpp)
target_link_libraries(udpclient PRIVATE nl-udp)

add_executable(httpserver examples/http/server.cpp)
target_link_libraries(httpserver PRIVATE nl-http)

if(NL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()