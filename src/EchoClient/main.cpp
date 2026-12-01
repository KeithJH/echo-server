#include "EchoServer/common.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <netinet/in.h>
#include <span>
#include <stop_token>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

constexpr size_t MAX_MESSAGE_SIZE = 1024 << 4;
typedef std::array<std::byte, MAX_MESSAGE_SIZE> message_buffer;
constexpr message_buffer gen_test_message_buffer()
{
	message_buffer test_buffer {};

	unsigned char val {0};
	for (auto &elem : test_buffer)
	{
		elem = std::byte {val++};
	}

	return test_buffer;
}
constexpr message_buffer message = gen_test_message_buffer();

void print_usage()
{
	std::puts("Usage: echo-client <socket_type> <argument> [send_message_size]\n");
	std::puts("echo-client inet <port>\n");
	std::puts("echo-client unix <path>\n");
}

class basic_client
{
	EchoServer::sockaddr_config _socket_config;
	size_t _num_bytes_to_send;

	std::vector<std::jthread> _long_requests;
	std::vector<std::jthread> _short_requests;

	std::atomic<int> _num_completed_requests {0};

	static bool recv_and_validate(int fd, const std::span<const std::byte> reference_data, std::span<std::byte> buffer)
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

	static bool echo_and_validate(int fd, const std::span<const std::byte> data)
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

	bool test_server_response(std::stop_token stoken, bool keepAlive)
	{
		int socketFd = EchoServer::open_socket(_socket_config);
		if (socketFd == -1) return false;

		if (!EchoServer::connect_socket(socketFd, _socket_config)) return false;

		auto message_span = std::span {message.data(), _num_bytes_to_send};
		do
		{
			if (!echo_and_validate(socketFd, message_span)) return false;
		}
		while (keepAlive && !stoken.stop_requested());

		::close(socketFd);
		return true;
	}

	void long_request_loop(std::stop_token stoken)
	{
		while (!stoken.stop_requested())
		{
			test_server_response(stoken, true);
			_num_completed_requests.fetch_add(1);
		}
	}

	void short_request_loop(std::stop_token stoken)
	{
		while (!stoken.stop_requested())
		{
			test_server_response(stoken, false);
			_num_completed_requests.fetch_add(1);
		}
	}

public:
	basic_client (EchoServer::sockaddr_config socket_config, size_t num_bytes_to_send) : _socket_config(socket_config), _num_bytes_to_send(num_bytes_to_send) { }

	void add_long_request()
	{
		_long_requests.emplace_back(std::bind_front(&basic_client::long_request_loop, this));
	}

	void add_short_request()
	{
		_short_requests.emplace_back(std::bind_front(&basic_client::short_request_loop, this));
	}

	void initialize(size_t num_long_requests, size_t num_short_requests)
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

	void clear_num_completed_requests() { _num_completed_requests.store(0); }
	int exchange_num_completed_requests(int new_value) { return _num_completed_requests.exchange(new_value); }
	size_t get_num_short_requests() { return _short_requests.size(); }
	size_t get_num_long_requests() { return _long_requests.size(); }
};

int main(int argc, char **argv)
{
	// Parse arguments
	if (argc < 3)
	{
		print_usage();
		return 1;
	}

	EchoServer::sockaddr_config socket_config;
	if (!EchoServer::parse_sockaddr_args(argv[1], argv[2], socket_config)) return 2;

	// TODO: Fail more gracefully with size of 0
	size_t num_bytes_to_send = 1024;
	if (argc > 3)
	{
		num_bytes_to_send = std::min(MAX_MESSAGE_SIZE, static_cast<size_t>(std::atoi(&argv[3][0])));
	}
	std::printf("Message size set to %zu (Max: %zu)\n\n", num_bytes_to_send, MAX_MESSAGE_SIZE);


	// Initial workers
	basic_client client { socket_config, num_bytes_to_send };
	client.initialize(1, 16);

	auto time_begin = std::chrono::steady_clock::now();
	client.clear_num_completed_requests();

	while (true)
	{
		::printf("%zu Long Requests, %zu Short Requests\n", client.get_num_long_requests(), client.get_num_short_requests());
		for (int i = 0; i < 15; i++)
		{
			using namespace std::literals;
			std::this_thread::sleep_for(2000ms);

			int number_of_runs = client.exchange_num_completed_requests(0);
			auto time_end = std::chrono::steady_clock::now();

			auto time_diff = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_begin).count();
			double rps = (number_of_runs * 1000) / static_cast<double>(time_diff);
			::printf("RPS: %f\n", rps);

			time_begin = time_end;
		}

		//client.add_short_request();
	}

	return 0;
}
