#pragma once
#include "EchoServer/common.hpp"
#include <span>
#include <vector>
namespace EchoServer
{
class epoll_client
{
	static constexpr size_t MAX_MESSAGE_SIZE = 1024 << 4;
	typedef std::array<std::byte, MAX_MESSAGE_SIZE> message_buffer;

	EchoServer::sockaddr_config _socket_config;
	std::span<const std::byte> _message;

	size_t _num_short_requests {0};
	size_t _num_long_requests {0};
	unsigned int _num_completed_requests {0};

	static constexpr int MAX_EPOLL_EVENTS = 100;
	int _epoll_fd;

	struct connection
	{
		bool is_connected {false};
		bool close_file {false};
		bool recv_pending {false};
		bool send_avail {false};
		bool keep_alive {false};
		int fd;
		size_t sent_bytes {0};
		size_t recvd_bytes {0};

		void prepare_for_reuse(int new_fd, bool new_is_connected, bool new_keep_alive)
		{
			fd = new_fd;
			keep_alive = new_keep_alive;
			is_connected = new_is_connected;

			close_file = false;
			recv_pending = false;
			send_avail = false;
			sent_bytes = 0;
			recvd_bytes = 0;
		}
	};
	std::vector<connection> _connections;

	bool handle_connect_stage(connection &conn);
	void send_stage(connection &conn);
	void recv_stage(connection &conn);

	void add_request(size_t connection_index, bool keep_alive);

public:
	epoll_client (EchoServer::sockaddr_config socket_config, std::span<const std::byte> message);

	void add_long_request();
	void add_short_request();

	void initialize(size_t num_long_requests, size_t num_short_requests);

	void run_iteration(int timeout_ms);

	void clear_num_completed_requests();
	unsigned int exchange_num_completed_requests(unsigned int new_value);
	size_t get_num_short_requests();
	size_t get_num_long_requests();
};
}
