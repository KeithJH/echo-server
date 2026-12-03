#pragma once
#include <array>
#include <cstddef>

// TODO: better place for these
constexpr size_t BUFFER_SIZE = 1024 * 2;
typedef std::array<std::byte, BUFFER_SIZE> buffer;

class epoll_server
{
	static constexpr int MAX_EPOLL_EVENTS = 100;
	int _listen_fd;
	int _epoll_fd;

	static constexpr size_t MAX_CONNECTIONS = 50;
	struct connection
	{
		bool in_use {false};
		bool close_file {false};
		bool recv_pending {false};
		bool send_avail {false};
		int fd;
		size_t head {0};
		size_t tail {0};
		size_t pending_bytes {0};
		buffer data;

		void prepare_for_reuse(int new_fd);
	};
	std::array<connection, MAX_CONNECTIONS> _connections;

	size_t get_available_connection_index();

	bool accept_client();

	void recv_current_buffer_nonblock(connection &conn);
	void try_drain_recv(connection &conn);

	void send_current_buffer_nonblock(connection &conn);

public:
	epoll_server(int listen_fd);
	bool initialize();
	bool iteration();
};

