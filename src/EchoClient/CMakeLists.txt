add_executable(echo-client main.cpp basic_client.cpp epoll_client.cpp)
target_link_libraries(echo-client EchoServer)
