#include "EchoServer/common.hpp"
#include <array>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <netinet/in.h>
#include <span>
#include <string_view>
#include <sys/epoll.h>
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

bool keep_running = true;
void signal_handler([[maybe_unused]] int signal)
{
	keep_running = false;
	std::puts("Interrupt received. Program will finish after next client close.\n");
}

struct basic_server
{
	int _socket_fd;

	static bool echo_buffer(int fd, const std::span<const std::byte> &data)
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

	static bool echo(int fd)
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

public:
	basic_server(int socket_fd) : _socket_fd {socket_fd} {};
	bool initialize() { return true; }
	bool iteration()
	{
		int client_fd = ::accept(_socket_fd, nullptr, nullptr);
		if (client_fd < 0)
		{
			std::perror("Error accepting a new client");
			return false;
		}

		if (!echo(client_fd))
		{
			std::perror("Failed while recv from client");
		}

		::close(client_fd);
		return true;
	}
};

class epoll_server
{
	static constexpr int MAX_EPOLL_EVENTS = 10;
	int _listen_fd;
	int _epoll_fd;

	bool accept_client()
	{

		int client_fd = ::accept(_listen_fd, nullptr, nullptr);
		if (client_fd < 0)
		{
			std::perror("Error accepting a new client");
			return false;
		}

		epoll_event add_client;
		add_client.events = EPOLLIN;
		add_client.data.fd = client_fd;
		if (epoll_ctl(_epoll_fd, EPOLL_CTL_ADD, client_fd, &add_client) == -1)
		{
			perror("Failed to add a new client to epoll");
			return false;
		}

		return true;
	}

public:
	epoll_server(int listen_fd) : _listen_fd {listen_fd} {};
	bool initialize()
	{
		_epoll_fd = epoll_create1(0);
		if (_epoll_fd == -1)
		{
			perror("Failed to create epoll fd");
			return false;
		}

		epoll_event add_server;
		add_server.events = EPOLLIN;
		add_server.data.fd = _listen_fd;
		if (epoll_ctl(_epoll_fd, EPOLL_CTL_ADD, _listen_fd, &add_server) == -1)
		{
			perror("Failed to add listening socket to epoll");
			return false;
		}

		return true;
	}

	bool iteration()
	{
		std::array<epoll_event, MAX_EPOLL_EVENTS> events;

		int num_events = epoll_wait(_epoll_fd, &events[0], events.size(), -1);
		if (num_events < 0)
		{
			perror("Failed to wait on epoll");
			return false;
		}

		for (size_t i = 0; i < static_cast<size_t>(num_events); i++)
		{
			auto &event = events[i];
			if (event.data.fd == _listen_fd)
			{
				accept_client();
			}
			else if (event.events & EPOLLIN)
			{
				buffer message_buffer;

				// TODO: non-blocking and check EAGAIN
				ssize_t read_bytes = ::recv(event.data.fd, &message_buffer[0], message_buffer.size(), 0);
				if (read_bytes < 0)
				{
					perror("Failed to recv from client");
				}
				if (read_bytes <= 0)
				{
					::close(event.data.fd);
					continue;
				}

				basic_server::echo_buffer(event.data.fd, std::span { message_buffer.data(), static_cast<size_t>(read_bytes) });
			}
		}

		return true;
	}
};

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
