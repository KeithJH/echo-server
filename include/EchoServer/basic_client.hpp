#pragma once

#include "EchoServer/common.hpp"
#include <span>
#include <thread>
#include <vector>

namespace EchoServer {
class basic_client
{
	static constexpr size_t MAX_MESSAGE_SIZE = 1024 << 4;
	typedef std::array<std::byte, MAX_MESSAGE_SIZE> message_buffer;

	EchoServer::sockaddr_config _socket_config;

	std::vector<std::jthread> _long_requests;
	std::vector<std::jthread> _short_requests;

	std::span<const std::byte> _message;
	std::atomic<unsigned int> _num_completed_requests {0};

	// TODO: extract these somewhere?
	static bool recv_and_validate(int fd, const std::span<const std::byte> reference_data, std::span<std::byte> buffer);
	static bool echo_and_validate(int fd, const std::span<const std::byte> data);

	bool test_server_response(std::stop_token stoken, bool keepAlive);

	void long_request_loop(std::stop_token stoken);
	void short_request_loop(std::stop_token stoken);

public:
	basic_client (EchoServer::sockaddr_config socket_config, std::span<const std::byte> message);

	void add_long_request();
	void add_short_request();
	void initialize(size_t num_long_requests, size_t num_short_requests);

	void run_iteration(int timeout_ms);

	void clear_num_completed_requests();
	unsigned int exchange_num_completed_requests(unsigned int new_value);
	size_t get_num_short_requests();
	size_t get_num_long_requests();
};}
