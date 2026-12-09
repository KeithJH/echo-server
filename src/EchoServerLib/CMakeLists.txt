add_library(EchoServer common.cpp basic_server.cpp basic_client.cpp epoll_server.cpp epoll_client.cpp uring_server.cpp)
target_include_directories(EchoServer PUBLIC ${PROJECT_SOURCE_DIR}/include)
