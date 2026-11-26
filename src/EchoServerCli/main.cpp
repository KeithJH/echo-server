#include <array>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <netinet/in.h>
#include <string_view>
#include <sys/un.h>
#include <unistd.h>

union sockaddr_union
{
	sockaddr_in inet_server_address;
	sockaddr_un unix_server_address;
};
struct sockaddr_config
{
	int socket_domain;
	sockaddr_union server_address;
};
sockaddr_config socket_config;

constexpr size_t BUFFER_SIZE = 1024;
typedef std::array<std::byte, BUFFER_SIZE> buffer;

void print_usage()
{
	std::puts("Usage: echo-server <socket_type> <argument>\n");
	std::puts("echo-server inet <port>\n");
	std::puts("echo-server unix <path>\n");
}

void arg_to_inet_config(const std::string_view arg, sockaddr_config &config)
{
	unsigned short port = static_cast<unsigned short>(std::atoi(arg.begin()));

	config.socket_domain = AF_INET;
	config.server_address.inet_server_address.sin_family = AF_INET;
	config.server_address.inet_server_address.sin_port = htons(port);
	config.server_address.inet_server_address.sin_addr.s_addr = INADDR_ANY;
}

void arg_to_unix_config(const std::string_view arg, sockaddr_config &config)
{
	config.socket_domain = AF_UNIX;
	config.server_address.unix_server_address.sun_family = AF_UNIX;

	strcpy(config.server_address.unix_server_address.sun_path, arg.begin());
}

bool parse_sockaddr_args(const std::string_view socket_domain, const std::string_view socket_arg, sockaddr_config &config)
{
	switch (socket_domain[0])
	{
		case 'i':
		case 'I':
		{
			arg_to_inet_config(socket_arg, config);
			break;
		}

		case 'u':
		case 'U':
		{
			arg_to_unix_config(socket_arg, config);
			break;
		}

		default:
		{
			std::fputs("Unknown socket type\n", stderr);
			return false;
		}
	}

	return true;
}

int open_socket(sockaddr_config &config)
{
	int fd = ::socket(config.socket_domain, SOCK_STREAM, 0);
	if (fd == -1)
	{
		std::perror("Could not create socket from config: ");
	}

	return fd;
}

bool bind_and_listen(sockaddr_config &config, int fd, int backlog = 4096)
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

bool echo_buffer(int fd, buffer &data, size_t bytes_to_send)
{
	size_t written_bytes {0};
	while (written_bytes < bytes_to_send)
	{
		ssize_t partial_write_bytes = ::send(fd, &data[0] + written_bytes, bytes_to_send - written_bytes, MSG_NOSIGNAL);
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
	buffer data;
	ssize_t read_bytes = ::recv(fd, &data[0], data.size(), 0);
	while (read_bytes > 0)
	{
		if (!echo_buffer(fd, data, static_cast<size_t>(read_bytes)))
		{
			break;
		}
		read_bytes = ::recv(fd, &data[0], data.size(), 0);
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

	if (!parse_sockaddr_args(argv[1], argv[2], socket_config)) return 2;

	int socket_fd = open_socket(socket_config);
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
	return 0;
}
