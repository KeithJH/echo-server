#include "EchoServer/common.hpp"
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <netinet/in.h>
#include <span>
#include <string_view>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

EchoServer::sockaddr_config socket_config;

constexpr size_t BUFFER_SIZE = 1024 * 2;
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
	static constexpr int MAX_EPOLL_EVENTS = 100;
	int _listen_fd;
	int _epoll_fd;

	static constexpr size_t MAX_CONNECTIONS = 50;
	struct connection
	{
		bool in_use;
		bool close_file;
		bool recv_pending;
		bool send_avail;
		int fd;
		size_t head;
		size_t tail;
		size_t pending_bytes;
		buffer data;

		void prepare_for_reuse(int new_fd)
		{
			in_use = true;
			fd = new_fd;
			close_file = false;
			recv_pending = false;
			send_avail = false;
			head = 0;
			tail = head;
			pending_bytes = 0;
		}
	};
	std::array<connection, MAX_CONNECTIONS> _connections;

	// TODO: start from last used index instead of always starting from zero?
	size_t get_available_connection_index()
	{
		for (size_t i = 0; i < _connections.size(); i++)
		{
			if (!_connections[i].in_use)
				return i;
		}
		return MAX_CONNECTIONS;
	}

	bool accept_client()
	{
		size_t connection_index = get_available_connection_index();
		if (connection_index >= MAX_CONNECTIONS)
		{
			std::fputs("Could not accept a new client due to lack of buffers\n", stderr);
			return false;
		}

		int client_fd = ::accept(_listen_fd, nullptr, nullptr);
		if (client_fd < 0)
		{
			std::perror("Error accepting a new client");
			return false;
		}

		epoll_event add_client;
		add_client.events = EPOLLIN | EPOLLOUT | EPOLLET;
		add_client.data.u64 = connection_index;
		if (epoll_ctl(_epoll_fd, EPOLL_CTL_ADD, client_fd, &add_client) == -1)
		{
			std::perror("Failed to add a new client to epoll");
			return false;
		}

		_connections[connection_index].prepare_for_reuse(client_fd);
		return true;
	}

	void recv_current_buffer_nonblock(connection &conn)
	{
		// While there is still room in the buffer
		while (conn.pending_bytes < conn.data.size())
		{
			size_t length_to_end = conn.data.size() - conn.tail;
			size_t bytes_to_read = conn.tail >= conn.head ? length_to_end : conn.head - conn.tail;

			ssize_t partial_read_bytes = ::recv(conn.fd, &conn.data[conn.tail], bytes_to_read, MSG_DONTWAIT);

			// Read more data
			if (partial_read_bytes > 0)
			{
				conn.tail = (conn.tail + static_cast<size_t>(partial_read_bytes)) % conn.data.size();
				conn.pending_bytes += static_cast<size_t>(partial_read_bytes);
			}
			// EOF
			else if (partial_read_bytes == 0)
			{
				conn.close_file = true;
				conn.recv_pending = false;

				return;
			}
			// Failure
			else
			{
				// Actual failure vs recv would block
				if (!EchoServer::error_is_would_block(errno))
				{
					std::perror("Failed to recv from client");
					conn.close_file = true;
				}
				conn.recv_pending = false;

				return;
			}
		}
	}

	void try_drain_recv(connection &conn)
	{
		// While there is more data to receive,
		// which could span multiple buffers
		while (conn.recv_pending)
		{
			// Recv as much as possible into current buffer
			recv_current_buffer_nonblock(conn);

			// Clear as much of the buffer as possible
			if (conn.send_avail)
			{
				send_current_buffer_nonblock(conn);
			}
			// We will have to wait for next send_avail event
			else
			{
				break;
			}
		}
	}

	void send_current_buffer_nonblock(connection &conn)
	{
		// While we still have pending bytes to send
		while (conn.pending_bytes > 0)
		{
			size_t length_to_end = conn.data.size() - conn.head;
			ssize_t partial_write_bytes = ::send(conn.fd, &conn.data[conn.head], std::min(length_to_end, conn.pending_bytes), MSG_NOSIGNAL | MSG_DONTWAIT);
			if (partial_write_bytes >= 0)
			{
				conn.head = (conn.head + static_cast<size_t>(partial_write_bytes)) % conn.data.size();
				conn.pending_bytes -= static_cast<size_t>(partial_write_bytes);
			}
			else
			{
				if (!EchoServer::error_is_would_block(errno))
				{
					std::perror("Failed during a send to client");
					conn.close_file = true;
					conn.pending_bytes = 0;
				}
				conn.send_avail = false;
			}
		}

		if (conn.pending_bytes == 0)
		{
			conn.head = 0;
			conn.tail = 0;
		}
	}

public:
	epoll_server(int listen_fd) : _listen_fd {listen_fd} {};
	bool initialize()
	{
		_epoll_fd = epoll_create1(0);
		if (_epoll_fd == -1)
		{
			std::perror("Failed to create epoll fd");
			return false;
		}

		// TODO: Consider EPOLLET for this as well
		epoll_event add_server;
		add_server.events = EPOLLIN;
		add_server.data.u64 = MAX_CONNECTIONS;
		if (epoll_ctl(_epoll_fd, EPOLL_CTL_ADD, _listen_fd, &add_server) == -1)
		{
			std::perror("Failed to add listening socket to epoll");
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
			std::perror("Failed to wait on epoll");
			return false;
		}

		for (size_t i = 0; i < static_cast<size_t>(num_events); i++)
		{
			auto &event = events[i];
			if (event.data.u64 == MAX_CONNECTIONS)
			{
				accept_client();
			}
			else
			{
				connection &conn = _connections[event.data.u64];

				// Set all states before deciding on actions
				if (event.events & EPOLLIN)  conn.recv_pending = true;
				if (event.events & EPOLLOUT) conn.send_avail = true;

				// recv as much data as possible,
				// internally sending as necessary as well
				try_drain_recv(conn);

				// We've already exhausted recv,
				// so send any remaining data we can
				if (conn.send_avail)
					send_current_buffer_nonblock(conn);

				// We've hit EOF and written all pending bytes
				if (conn.pending_bytes == 0 && conn.close_file)
				{
					conn.in_use = false;
					::close(conn.fd);
					continue;
				}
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
