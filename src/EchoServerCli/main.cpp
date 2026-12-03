#include "EchoServer/common.hpp"
#include "epoll_server.hpp"
#include "basic_server.hpp"
#include <csignal>
#include <cstdio>

EchoServer::sockaddr_config socket_config;

void print_usage()
{
	std::puts("Usage: echo-server <socket_type> <argument>\n");
	std::puts("echo-server inet <port>\n");
	std::puts("echo-server unix <path>\n");
}

bool bind_and_listen(EchoServer::sockaddr_config &config, int fd, int backlog = 4096)
{
	if (::bind(fd, reinterpret_cast<sockaddr *>(&config.server_address),
			config.socket_domain == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_un)) == -1)
	{
		std::perror("Could not bind to server socket");
		return false;
	}

	if (::listen(fd, backlog) == -1)
	{
		std::perror("Could not listen on server socket");
		return false;
	}

	return true;
}

bool keep_running = true;
void signal_handler([[maybe_unused]] int signal)
{
	keep_running = false;
	std::puts("Interrupt received. Program will finish after next client close.\n");
}

int main(int argc, char **argv)
{
	if (argc < 3)
	{
		print_usage();
		return 1;
	}

	if (!EchoServer::parse_sockaddr_args(argv[1], argv[2], socket_config)) return 2;

	int socket_fd = EchoServer::open_socket(socket_config);
	if (socket_fd == -1) return 3;

	if (!bind_and_listen(socket_config, socket_fd)) return 4;

	epoll_server server {socket_fd};
	if (!server.initialize()) return 5;

	std::signal(SIGINT, signal_handler);
	while (keep_running)
	{
		server.iteration();
	}

	EchoServer::close_socket(socket_fd, socket_config);
	return 0;
}
