add_executable(raw-socket-tcpserver tcp/raw/server.cpp)
add_executable(raw-socket-tcpclient tcp/raw/client.cpp)
add_executable(raw-socket-udpserver udp/raw/server.cpp)
add_executable(raw-socket-udpclient udp/raw/client.cpp)

add_executable(tcpserver tcp/wrapper/server.cpp)
target_link_libraries(tcpserver PRIVATE nl-tcp)

add_executable(tcpclient tcp/wrapper/client.cpp)
target_link_libraries(tcpclient PRIVATE nl-tcp)

add_executable(udpserver udp/wrapper/server.cpp)
target_link_libraries(udpserver PRIVATE nl-udp)

add_executable(udpclient udp/wrapper/client.cpp)
target_link_libraries(udpclient PRIVATE nl-udp)

add_executable(httpserver http/server.cpp)
target_link_libraries(httpserver PRIVATE nl-http)
