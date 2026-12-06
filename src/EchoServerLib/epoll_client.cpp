#include "EchoServer/epoll_client.hpp"
#include <cstdio>
#include <sys/epoll.h>
#include <unistd.h>

namespace EchoServer
{
bool epoll_client::handle_connect_stage(connection &conn)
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

void epoll_client::send_stage(connection &conn)
{
	while (!conn.close_file && conn.send_avail && conn.sent_bytes < _message.size())
	{
		ssize_t partial_write_bytes = ::send(conn.fd, &_message[conn.sent_bytes], _message.size() - conn.sent_bytes, MSG_NOSIGNAL | MSG_DONTWAIT);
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

void epoll_client::recv_stage(connection &conn)
{
	while (!conn.close_file && conn.recv_pending && conn.recvd_bytes < _message.size())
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
			if (conn.recvd_bytes >= _message.size())
			{
				if (!conn.close_file)
					_num_completed_requests++;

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

void epoll_client::add_request(size_t connection_index, bool keep_alive)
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

epoll_client::epoll_client (EchoServer::sockaddr_config socket_config, std::span<const std::byte> message) : _socket_config(socket_config), _message(message) { }

void epoll_client::add_long_request()
{
	_connections.emplace_back();
	add_request(_connections.size() - 1, true);
}

void epoll_client::add_short_request()
{
	_connections.emplace_back();
	add_request(_connections.size() - 1, false);
}

void epoll_client::initialize(size_t num_long_requests, size_t num_short_requests)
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

void epoll_client::run_iteration(int timeout_ms)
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

void epoll_client::clear_num_completed_requests() { _num_completed_requests = 0; }
unsigned int epoll_client::exchange_num_completed_requests(unsigned int new_value)
{
	auto old_value = _num_completed_requests;
	_num_completed_requests = new_value;

	return old_value;
}

size_t epoll_client::get_num_short_requests() { return _num_short_requests; }
size_t epoll_client::get_num_long_requests() { return _num_long_requests; }
}
