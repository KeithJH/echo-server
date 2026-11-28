#include "EchoServer/common.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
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

std::atomic<int> num_requests{0};

EchoServer::sockaddr_config socket_config;
int socket_domain;
size_t num_bytes_to_send;

bool test_server_response(std::stop_token, bool );
void request_loop(std::stop_token);
void long_request_loop(std::stop_token);

void print_usage()
{
	std::puts("Usage: echo-client <socket_type> <argument> [send_message_size]\n");
	std::puts("echo-client inet <port>\n");
	std::puts("echo-client unix <path>\n");
}

int main(int argc, char **argv)
{
	// Parse arguments
	if (argc < 3)
	{
		print_usage();
		return 1;
	}

	if (!EchoServer::parse_sockaddr_args(argv[1], argv[2], socket_config)) return 2;

	// TODO: Fail more gracefully with size of 0
	num_bytes_to_send = 1024;
	if (argc > 3)
	{
		num_bytes_to_send = std::max(MAX_MESSAGE_SIZE, static_cast<size_t>(std::atoi(&argv[2][0])));
	}
	std::printf("Message size set to %zu (Max: %zu)\n\n", num_bytes_to_send, MAX_MESSAGE_SIZE);


	// Initial worker threads
	std::vector<std::jthread> request_threads;
	//request_threads.emplace_back(long_request_loop);
	for (int i = 0; i < 16; i++)
	{
		request_threads.emplace_back(request_loop);
	}

	auto time_begin = std::chrono::steady_clock::now();
	num_requests = 0;

	while (true)
	{
		::printf("%zu Threads\n", request_threads.size());
		for (int i = 0; i < 15; i++)
		{
			using namespace std::literals;
			std::this_thread::sleep_for(2000ms);

			int number_of_runs = num_requests.exchange(0);
			auto time_end = std::chrono::steady_clock::now();

			auto time_diff = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_begin).count();
			double rps = (number_of_runs * 1000) / static_cast<double>(time_diff);
			::printf("RPS: %f\n", rps);

			time_begin = time_end;
		}

		// Ramp up worker threads, if desired
		//request_threads.emplace_back(request_loop);
	}

	return 0;
}

void long_request_loop(std::stop_token stoken)
{
	while (!stoken.stop_requested())
	{
		test_server_response(stoken, true);
		num_requests++;
	}
}

void request_loop(std::stop_token stoken)
{
	while (!stoken.stop_requested())
	{
		test_server_response(stoken, false);
		num_requests++;
	}
}

bool send_bytes(int fd, const std::span<const std::byte> data)
{
	size_t writtenBytes {0};

	while (writtenBytes < data.size())
	{
			ssize_t partialWrittenBytes =
				::send(fd, &data[0] + writtenBytes, data.size() - writtenBytes, 0);
			if (partialWrittenBytes <= 0)
			{
				std::puts("Failed to send bytes to client\n");
				::close(fd);
				return false;
			}

			writtenBytes += static_cast<size_t>(partialWrittenBytes);
	}

	return true;
}

bool recv_and_validate(int fd, const std::span<const std::byte> reference_data, std::span<std::byte> buffer)
{
	size_t readBytes = 0;
	while (readBytes < num_bytes_to_send)
	{
		auto newBytes = ::recv(fd, &buffer[0], buffer.size(), 0);
		if (newBytes < 0)
		{
			std::puts("Failed to recv bytes from the client\n");
			::close(fd);
			return false;
		}

#if 1
		for (size_t i = 0; i < static_cast<size_t>(newBytes); i++)
		{
			if (buffer[i] != reference_data[i + readBytes])
			{
				std::puts("Something was wrong with the contents of the message echo'd back!\n");
				::close(fd);
				return false;
			}
		}
#endif

		readBytes += static_cast<size_t>(newBytes);
	}

	if (readBytes != num_bytes_to_send)
	{
		std::puts("Something was wrong with the length of the message echo'd back!\n");
		::close(fd);
		return false;
	}

	return true;
}

bool connect_socket(int fd, EchoServer::sockaddr_config &config)
{
	int connectResult = ::connect(fd, reinterpret_cast<sockaddr *>(&config.server_address),
							   config.socket_domain == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_un));
	if (connectResult == -1)
	{
		::puts("Could not connect to server\n");
		return false;
	}

	return true;
}

bool test_server_response(std::stop_token stoken, bool keepAlive)
{
	int socketFd = EchoServer::open_socket(socket_config);
	if (socketFd == -1) return false;

	if (!connect_socket(socketFd, socket_config)) return false;

	auto message_span = std::span {message.data(), num_bytes_to_send};
	message_buffer receive_buffer;
	do
	{
		if (!send_bytes(socketFd, message_span)) return false;
		if (!recv_and_validate(socketFd, message_span, receive_buffer)) return false;
	}
	while (keepAlive && !stoken.stop_requested());

	::close(socketFd);
	return true;
}
