#include "EchoServer/basic_client.hpp"
#include <functional>
#include <unistd.h>

namespace EchoServer
{
bool basic_client::recv_and_validate(int fd, const std::span<const std::byte> reference_data, std::span<std::byte> buffer)
{
	size_t readBytes = 0;
	while (readBytes < reference_data.size())
	{
		auto newBytes = ::recv(fd, &buffer[0], buffer.size(), 0);
		if (newBytes < 0)
		{
			std::perror("Failed to recv bytes from the client");
			return false;
		}

		for (size_t i = 0; i < static_cast<size_t>(newBytes); i++)
		{
			if (buffer[i] != reference_data[i + readBytes])
			{
				std::fputs("Something was wrong with the contents of the message echo'd back!\n", stderr);
				return false;
			}
		}

		readBytes += static_cast<size_t>(newBytes);
	}

	if (readBytes != reference_data.size())
	{
		std::fputs("Something was wrong with the length of the message echo'd back!\n", stderr);
		return false;
	}

	return true;
}

bool basic_client::echo_and_validate(int fd, const std::span<const std::byte> data)
{
	size_t written_bytes {0};
	message_buffer receive_buffer;

	while (written_bytes < data.size())
	{
		ssize_t partial_written_bytes =
			::send(fd, &data[0] + written_bytes, data.size() - written_bytes, 0);
		if (partial_written_bytes <= 0)
		{
			std::perror("Failed to send bytes to client");
			::close(fd);
			return false;
		}

		if (!recv_and_validate(fd, data.subspan(written_bytes, static_cast<size_t>(partial_written_bytes)), receive_buffer))
		{
			::close(fd);
			return false;
		}
		written_bytes += static_cast<size_t>(partial_written_bytes);
	}

	return true;
}

bool basic_client::test_server_response(std::stop_token stoken, bool keepAlive)
{
	int socketFd = EchoServer::open_socket(_socket_config);
	if (socketFd == -1) return false;

	if (!EchoServer::connect_socket(socketFd, _socket_config))
	{
		::close(socketFd);
		return false;
	}

	do
	{
		if (!echo_and_validate(socketFd, _message))
		{
			::close(socketFd);
			return false;
		}
		_num_completed_requests.fetch_add(1);
	}
	while (keepAlive && !stoken.stop_requested());

	::close(socketFd);
	return true;
}

void basic_client::long_request_loop(std::stop_token stoken)
{
	while (!stoken.stop_requested())
	{
		test_server_response(stoken, true);
	}
}

void basic_client::short_request_loop(std::stop_token stoken)
{
	while (!stoken.stop_requested())
	{
		test_server_response(stoken, false);
	}
}

basic_client::basic_client (EchoServer::sockaddr_config socket_config, std::span<const std::byte> message) :
	_socket_config(socket_config), _message(message) { }

void basic_client::add_long_request()
{
	_long_requests.emplace_back(std::bind_front(&basic_client::long_request_loop, this));
}

void basic_client::add_short_request()
{
	_short_requests.emplace_back(std::bind_front(&basic_client::short_request_loop, this));
}

void basic_client::initialize(size_t num_long_requests, size_t num_short_requests)
{
	for (size_t i = 0; i < num_long_requests; i++)
	{
		add_long_request();
	}

	for (size_t i = 0; i < num_short_requests; i++)
	{
		add_short_request();
	}
}

void basic_client::run_iteration(int timeout_ms)
{
	std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
}

void basic_client::clear_num_completed_requests() { _num_completed_requests.store(0); }
unsigned int basic_client::exchange_num_completed_requests(unsigned int new_value) { return _num_completed_requests.exchange(new_value); }
size_t basic_client::get_num_short_requests() { return _short_requests.size(); }
size_t basic_client::get_num_long_requests() { return _long_requests.size(); }
}
