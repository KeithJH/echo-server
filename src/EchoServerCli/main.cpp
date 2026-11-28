#include "EchoServer/common.hpp"
#include <array>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <netinet/in.h>
#include <span>
#include <string_view>
#include <sys/un.h>
#include <unistd.h>

EchoServer::sockaddr_config socket_config;

constexpr size_t BUFFER_SIZE = 1024;
typedef std::array<std::byte, BUFFER_SIZE> buffer;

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

void close_socket(int fd)
{
	if (::close(fd) == -1)
	{
		std::perror("Could not close server socket");
	}
	else
	{
		std::puts("Server socket closed\n");
	}
}

bool keep_running = true;
void signal_handler([[maybe_unused]] int signal)
{
	keep_running = false;
	std::puts("Interrupt received. Program will finish after next client close.\n");
}

bool echo_buffer(int fd, const std::span<const std::byte> &data)
{
	size_t written_bytes {0};
	while (written_bytes < data.size())
	{
		ssize_t partial_write_bytes = ::send(fd, &data[0] + written_bytes, data.size() - written_bytes, MSG_NOSIGNAL);
		if (partial_write_bytes <= 0)
		{
			std::perror("Failed during a send to client");
			return false;
		}

		written_bytes += static_cast<size_t>(partial_write_bytes);
	}

	return true;
}

bool echo(int fd)
{
	buffer data_buffer;
	auto data_span = std::span { data_buffer };

	ssize_t read_bytes = ::recv(fd, &data_buffer[0], data_buffer.size(), 0);
	while (read_bytes > 0)
	{
		if (!echo_buffer(fd, data_span.subspan(0, static_cast<size_t>(read_bytes))))
		{
			break;
		}
		read_bytes = ::recv(fd, &data_buffer[0], data_buffer.size(), 0);
	}

	return read_bytes == 0;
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

	std::signal(SIGINT, signal_handler);
	while (keep_running)
	{
		int client_fd = ::accept(socket_fd, nullptr, nullptr);
		if (client_fd < 0)
		{
			std::perror("Error accepting a new client");
			continue;
		}

		if (!echo(client_fd))
		{
			std::perror("Failed while recv from client");
		}
		::close(client_fd);
	}

	close_socket(socket_fd);
	if (socket_config.socket_domain == AF_UNIX)
	{
		// TODO: refactor
		::unlink(socket_config.server_address.unix_server_address.sun_path);
	}

	return 0;
}
