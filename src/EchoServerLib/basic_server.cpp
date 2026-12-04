#include "EchoServer/basic_server.hpp"
#include <cstdio>
#include <span>
#include <sys/socket.h>
#include <unistd.h>

// TODO: better place for these
constexpr size_t BUFFER_SIZE = 1024 * 2;
typedef std::array<std::byte, BUFFER_SIZE> buffer;

namespace EchoServer
{
static bool send_buffer(int fd, const std::span<const std::byte> &data)
{
	size_t written_bytes{0};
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

static void echo(int fd)
{
	buffer data_buffer;
	auto data_span = std::span{data_buffer};

	ssize_t read_bytes = ::recv(fd, &data_buffer[0], data_buffer.size(), 0);


	while (read_bytes > 0)
	{
		if (!send_buffer(fd, data_span.subspan(0, static_cast<size_t>(read_bytes))))
		{
			break;
		}
		read_bytes = ::recv(fd, &data_buffer[0], data_buffer.size(), 0);
	}

	if (read_bytes == -1)
	{
		std::perror("Failed to recv from client");
	}
}

basic_server::basic_server(int socket_fd) : _socket_fd{socket_fd} {};
bool basic_server::initialize() { return true; }
bool basic_server::iteration()
{
	int client_fd = ::accept(_socket_fd, nullptr, nullptr);
	if (client_fd < 0)
	{
		std::perror("Error accepting a new client");
		return false;
	}

	echo(client_fd);

	::close(client_fd);
	return true;
}
}
