#include "EchoServer/epoll_server.hpp"
#include "EchoServer/common.hpp"
#include <cerrno>
#include <cstdio>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace EchoServer
{
void epoll_server::connection::prepare_for_reuse(int new_fd)
{
	fd = new_fd;

	in_use  = true;
	close_file = false;
	recv_pending = false;
	send_avail = false;
	head = 0;
	tail = head;
	pending_bytes = 0;
	// leave data untouched
}

// TODO: start from last used index instead of always starting from zero?
size_t epoll_server::get_available_connection_index()
{
	for (size_t i = 0; i < _connections.size(); i++)
	{
		if (!_connections[i].in_use)
			return i;
	}
	return MAX_CONNECTIONS;
}

bool epoll_server::accept_client()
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

void epoll_server::recv_current_buffer_nonblock(connection &conn)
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

void epoll_server::try_drain_recv(connection &conn)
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

void epoll_server::send_current_buffer_nonblock(connection &conn)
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

epoll_server::epoll_server(int listen_fd) : _listen_fd {listen_fd} {};

bool epoll_server::initialize()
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

bool epoll_server::iteration()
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
}
