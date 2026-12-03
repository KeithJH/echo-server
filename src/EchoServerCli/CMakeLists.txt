add_executable(echo-server main.cpp basic_server.cpp epoll_server.cpp)
target_link_libraries(echo-server EchoServer)
