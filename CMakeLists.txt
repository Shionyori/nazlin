cmake_minimum_required(VERSION 3.10)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

project(nazlin VERSION 0.1.0)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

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

function(nl_set_include_dirs target)
    target_include_directories(${target} PUBLIC
        $<BUILD_INTERFACE:${NAZLIN_INCLUDE_ROOT}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/nazlin>)
endfunction()

add_library(nl-base STATIC
    lib/base/logger.cpp
)
nl_set_include_dirs(nl-base)

add_library(nl-socket STATIC
    lib/socket/socket.cpp
)
target_link_libraries(nl-socket PUBLIC nl-base)
nl_set_include_dirs(nl-socket)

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
nl_set_include_dirs(nl-core)

add_library(nl-tcp STATIC
    lib/tcp/tcpserver.cpp
    lib/tcp/tcpclient.cpp
)
target_link_libraries(nl-tcp PUBLIC nl-core nl-socket)
nl_set_include_dirs(nl-tcp)

add_library(nl-udp STATIC
    lib/udp/udpserver.cpp
    lib/udp/udpclient.cpp
)
target_link_libraries(nl-udp PUBLIC nl-socket)
nl_set_include_dirs(nl-udp)

add_library(nl-http STATIC
    lib/http/httprequest.cpp
    lib/http/httpresponse.cpp
    lib/http/httpcontext.cpp
    lib/http/httpserver.cpp
)
target_link_libraries(nl-http PUBLIC nl-tcp nl-core)
nl_set_include_dirs(nl-http)

# 汇总接口目标：消费方只需链接 nazlin::nazlin
add_library(nazlin INTERFACE)
target_link_libraries(nazlin INTERFACE nl-http nl-udp nl-tcp)
add_library(nazlin::nazlin ALIAS nazlin)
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

# 安装与导出
install(TARGETS nl-base nl-socket nl-core nl-tcp nl-udp nl-http nazlin
    EXPORT nazlinTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})

install(DIRECTORY lib/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/nazlin
    FILES_MATCHING PATTERN "*.h")

install(EXPORT nazlinTargets
    NAMESPACE nazlin::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nazlin)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/nazlinConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/nazlinConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nazlin)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/nazlinConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/nazlinConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/nazlinConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nazlin)
