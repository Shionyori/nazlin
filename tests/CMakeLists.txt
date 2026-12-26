function(nl_add_test name link_libs)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE ${link_libs})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60)
endfunction()

nl_add_test(logger_test nl-base base/logger_test.cpp)

nl_add_test(buffer_test nl-core core/buffer_test.cpp)
nl_add_test(eintr_test nl-core core/eintr_test.cpp)
nl_add_test(timerqueue_test nl-core core/timerqueue_test.cpp)
nl_add_test(eventloop_timer_test nl-core core/eventloop_timer_test.cpp)
nl_add_test(eventloop_exception_test nl-core core/eventloop_exception_test.cpp)
nl_add_test(eventloop_thread_test nl-core core/eventloop_thread_test.cpp)

if(NOT NL_SANITIZE AND NOT NL_TSAN)
    nl_add_test(eventloop_affinity_test nl-core core/eventloop_affinity_test.cpp)
endif()

nl_add_test(socket_address_test nl-socket socket/socket_address_test.cpp)
nl_add_test(socket_connect_test nl-socket socket/socket_connect_test.cpp)

nl_add_test(idle_timeout_test nl-tcp tcp/idle_timeout_test.cpp)
nl_add_test(backpressure_test nl-tcp tcp/backpressure_test.cpp)
nl_add_test(tcpserver_start_test nl-tcp tcp/tcpserver_start_test.cpp)
nl_add_test(tcpserver_start_rollback_test nl-tcp tcp/tcpserver_start_rollback_test.cpp)
target_link_options(tcpserver_start_rollback_test PRIVATE
    "-Wl,--wrap=timerfd_create"
    "-Wl,--wrap=epoll_ctl")

nl_add_test(http_context_test nl-http http/http_context_test.cpp)
nl_add_test(http_request_test nl-http http/http_request_test.cpp)
nl_add_test(http_response_test nl-http http/http_response_test.cpp)
nl_add_test(http_head_test nl-http http/http_head_test.cpp)
nl_add_test(http_limits_test nl-http http/http_limits_test.cpp)
nl_add_test(http_timeout_test nl-http http/http_timeout_test.cpp)
nl_add_test(http_multithread_test nl-http http/http_multithread_test.cpp)
nl_add_test(http_pipelining_test nl-http http/http_pipelining_test.cpp)
nl_add_test(stop_test nl-http http/stop_test.cpp)
