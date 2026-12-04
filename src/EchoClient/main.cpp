#include "EchoServer/common.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <netinet/in.h>
#include <span>
#include <stop_token>
#include <sys/epoll.h>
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

	std::atomic<unsigned int> _num_completed_requests {0};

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

		if (!EchoServer::connect_socket(socketFd, _socket_config))
		{
			::close(socketFd);
			return false;
		}

		auto message_span = std::span {message.data(), _num_bytes_to_send};
		do
		{
			if (!echo_and_validate(socketFd, message_span))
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

	void long_request_loop(std::stop_token stoken)
	{
		while (!stoken.stop_requested())
		{
			test_server_response(stoken, true);
		}
	}

	void short_request_loop(std::stop_token stoken)
	{
		while (!stoken.stop_requested())
		{
			test_server_response(stoken, false);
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

	void run_iteration(int timeout_ms)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
	}

	void clear_num_completed_requests() { _num_completed_requests.store(0); }
	unsigned int exchange_num_completed_requests(unsigned int new_value) { return _num_completed_requests.exchange(new_value); }
	size_t get_num_short_requests() { return _short_requests.size(); }
	size_t get_num_long_requests() { return _long_requests.size(); }
};

class epoll_client
{
	EchoServer::sockaddr_config _socket_config;
	size_t _num_bytes_to_send;

	size_t _num_short_requests {0};
	size_t _num_long_requests {0};
	unsigned int _num_completed_requests {0};

	static constexpr int MAX_EPOLL_EVENTS = 100;
	int _epoll_fd;

	struct connection
	{
		bool is_connected {false};
		bool close_file;
		bool recv_pending;
		bool send_avail;
		bool keep_alive;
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

	bool handle_connect_stage(connection &conn)
	{
		if (!conn.is_connected)
		{
			int connect_result;
			socklen_t result_len = sizeof(connect_result);
			if (getsockopt(conn.fd, SOL_SOCKET, SO_ERROR, &connect_result, &result_len) < 0)
			{
				std::perror("Could not verify socket connection status");
				::close(conn.fd);
			}

			if (connect_result < 0)
			{
				std::perror("Socket in error state while connecting");
			}

			conn.is_connected = connect_result == 0;
		}

		return conn.is_connected;
	}

	void send_stage(connection &conn)
	{
		while (!conn.close_file && conn.send_avail && conn.sent_bytes < _num_bytes_to_send)
		{
			ssize_t partial_write_bytes = ::send(conn.fd, &message[conn.sent_bytes], _num_bytes_to_send - conn.sent_bytes, MSG_NOSIGNAL | MSG_DONTWAIT);
			if (partial_write_bytes >= 0)
			{
				conn.sent_bytes += static_cast<size_t>(partial_write_bytes);
			}
			else
			{
				if (!EchoServer::error_is_would_block(errno))
				{
					std::perror("Failed during a send to client");
					conn.close_file = true;
				}
				conn.send_avail = false;
			}
		}
	}

	void recv_stage(connection &conn)
	{
		while (!conn.close_file && conn.recv_pending && conn.recvd_bytes < _num_bytes_to_send)
		{
			message_buffer buffer;
			ssize_t partial_read_bytes = ::recv(conn.fd, &buffer[0], buffer.size(), MSG_DONTWAIT);

			// Read more data
			if (partial_read_bytes > 0)
			{
				for (size_t j = 0; j < static_cast<size_t>(partial_read_bytes); j++)
				{
					unsigned char expected_value = static_cast<unsigned char>((conn.recvd_bytes + j) % 256);
					if (buffer[j] != std::byte {expected_value})
					{
						std::fputs("Something was wrong with the contents of the message echo'd back!\n", stderr);
						conn.close_file = true;
					}
				}

				conn.recvd_bytes += static_cast<size_t>(partial_read_bytes);
				if (conn.recvd_bytes >= _num_bytes_to_send)
				{
					if (conn.keep_alive)
					{
						conn.sent_bytes = 0;
						conn.recvd_bytes = 0;
						send_stage(conn);
					}
					else
					{
						conn.close_file = true;
					}
					_num_completed_requests++;
				}
			}
			// EOF
			else if (partial_read_bytes == 0)
			{
				// We shouldn't really hit this as we will be the one closing
				// the connection, not the server
				conn.recv_pending = false;
			}
			// Failure
			else
			{
				conn.recv_pending = false;

				// Actual failure vs recv would block
				if (!EchoServer::error_is_would_block(errno))
				{
					std::perror("Failed to recv from client");
					conn.close_file = true;
				}
			}
		}
	}

	void add_request(size_t connection_index, bool keep_alive)
	{
		int socket_fd = EchoServer::open_socket(_socket_config, true);
		if (socket_fd == -1) return;

		// TODO: Even connecting on a nonblocking socket causes the program to slow...
		int connect_result = EchoServer::connect_socket_result(socket_fd, _socket_config);
		if (connect_result < 0 && connect_result != -EINPROGRESS)
		{
			std::perror("Could not connect to socket");
			return;
		}

		epoll_event add_connection;
		add_connection.events = EPOLLIN | EPOLLOUT | EPOLLET;
		add_connection.data.u64 = connection_index;
		if (epoll_ctl(_epoll_fd, EPOLL_CTL_ADD, socket_fd, &add_connection) == -1)
		{
			std::perror("Failed to add a new connection to epoll");
			return;
		}

		_connections[connection_index].prepare_for_reuse(socket_fd, connect_result == 0, keep_alive);

		if (keep_alive)
			_num_long_requests++;
		else
			_num_short_requests++;
	}

public:
	epoll_client (EchoServer::sockaddr_config socket_config, size_t num_bytes_to_send) : _socket_config(socket_config), _num_bytes_to_send(num_bytes_to_send) { }

	void add_long_request()
	{
		_connections.emplace_back();
		add_request(_connections.size() - 1, true);
	}

	void add_short_request()
	{
		_connections.emplace_back();
		add_request(_connections.size() - 1, false);
	}

	void initialize(size_t num_long_requests, size_t num_short_requests)
	{
		_epoll_fd = epoll_create1(0);
		if (_epoll_fd == -1)
		{
			std::perror("Failed to create epoll fd");
			return;
		}

		_connections.reserve(num_long_requests + num_short_requests);
		for (size_t i = 0; i < num_long_requests; i++)
		{
			add_long_request();
		}

		for (size_t i = 0; i < num_short_requests; i++)
		{
			add_short_request();
		}
	}

	void run_iteration(int timeout_ms)
	{
		std::array<epoll_event, MAX_EPOLL_EVENTS> events;

		int num_events = epoll_wait(_epoll_fd, &events[0], events.size(), timeout_ms);
		if (num_events < 0)
		{
			std::perror("Failed to wait on epoll");
			return;
		}

		for (size_t i = 0; i < static_cast<size_t>(num_events); i++)
		{
			auto &event = events[i];
			connection &conn = _connections[event.data.u64];

			// Check for connect
			if (!handle_connect_stage(conn))
				continue;

			// Set all states before deciding on actions
			if (event.events & EPOLLIN)  conn.recv_pending = true;
			if (event.events & EPOLLOUT) conn.send_avail = true;

			send_stage(conn);
			recv_stage(conn);

			if (conn.close_file)
			{
				::close(conn.fd);

				if (conn.keep_alive)
					_num_long_requests--;
				else
					_num_short_requests--;

				add_request(event.data.u64, conn.keep_alive);
			}
		}
	}

	void clear_num_completed_requests() { _num_completed_requests = 0; }
	unsigned int exchange_num_completed_requests(unsigned int new_value)
	{
		auto old_value = _num_completed_requests;
		_num_completed_requests = new_value;

		return old_value;
	}

	size_t get_num_short_requests() { return _num_short_requests; }
	size_t get_num_long_requests() { return _num_long_requests; }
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

	size_t num_bytes_to_send = 1024;
	if (argc > 3)
	{
		num_bytes_to_send = std::min(MAX_MESSAGE_SIZE, static_cast<size_t>(std::atoi(&argv[3][0])));
	}
	std::printf("Message size set to %zu (Max: %zu)\n\n", num_bytes_to_send, MAX_MESSAGE_SIZE);


	// Initial workers
	epoll_client client { socket_config, num_bytes_to_send };
	client.initialize(0, 16);

	auto time_begin = std::chrono::steady_clock::now();
	client.clear_num_completed_requests();

	constexpr int status_freq_ms = 2000;
	while (true)
	{
		::printf("%zu Long Requests, %zu Short Requests\n", client.get_num_long_requests(), client.get_num_short_requests());

		int timeout_ms = status_freq_ms;
		for (int i = 0; i < 15;)
		{
			client.run_iteration(timeout_ms);

			auto time_end = std::chrono::steady_clock::now();
			auto time_diff = std::chrono::duration_cast<std::chrono::duration<int, std::milli>>(time_end - time_begin).count();
			timeout_ms -= time_diff;

			if (time_diff >= status_freq_ms)
			{
				auto number_of_runs = client.exchange_num_completed_requests(0);
				double rps = (number_of_runs * static_cast<double>(1000)) / static_cast<double>(time_diff);
				::printf("RPS: %f\n", rps);

				time_begin = time_end;
				timeout_ms = status_freq_ms;
				i++;
			}
		}

		//client.add_short_request();
	}

	return 0;
}
