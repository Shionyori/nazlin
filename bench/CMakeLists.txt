add_executable(http_server_bench http/server.cpp)
target_link_libraries(http_server_bench PRIVATE nl-http)

add_executable(http_loadgen_bench http/loadgen.cpp)
target_link_libraries(http_loadgen_bench PRIVATE pthread)

add_executable(tcp_echo_server_bench tcp/echo_server.cpp)
target_link_libraries(tcp_echo_server_bench PRIVATE nl-tcp)

add_executable(tcp_loadgen_bench tcp/loadgen.cpp)
target_link_libraries(tcp_loadgen_bench PRIVATE pthread)

add_executable(micro_bench micro/bench.cpp)
target_link_libraries(micro_bench PRIVATE nl-http pthread)
