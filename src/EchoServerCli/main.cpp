#include "EchoServer/common.hpp"
#include "EchoServer/epoll_server.hpp"
#include "EchoServer/basic_server.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <liburing.h>
#include <signal.h>

void print_usage()
{
	std::puts("Usage: echo-server <socket_type> <argument>\n");
	std::puts("echo-server inet <port>\n");
	std::puts("echo-server unix <path>\n");
}

std::atomic<bool> keep_running = true;
void signal_handler([[maybe_unused]] int signal)
{
	keep_running = false;
	std::puts("Interrupt received. Program will finish after next client close.\n");
}

bool register_signal_handler()
{
	struct sigaction signal_action {};
	signal_action.sa_handler = signal_handler;
	if (sigaction(SIGINT, &signal_action, NULL) == -1)
	{
		std::perror("Could not register signal handler");
		return false;
	}

	return true;
}

class uring_server
{
	static constexpr unsigned int QUEUE_DEPTH = 100;
	static constexpr unsigned int MAX_CONNECTIONS = 50;

	static constexpr size_t BUFFER_SIZE = 1024 * 2;
	typedef std::array<std::byte, BUFFER_SIZE> buffer;

	struct sqe_data
	{
		enum class operation_type : unsigned short { ACCEPT = 0, RECV, SEND, CLOSE };

		operation_type operation;
		unsigned int connection_index;

		sqe_data(operation_type op, unsigned int ci) : operation(op), connection_index(ci) {}
	};
	static_assert(sizeof(sqe_data) == sizeof(__u64));

	struct connection
	{
		bool in_use {false};
		bool close_file {false};
		bool recv_inflight {false};
		int fd;
		size_t head {0};
		size_t tail {0};
		size_t pending_bytes {0};
		buffer data;

		void prepare_for_reuse(int new_fd)
		{
			fd = new_fd;

			in_use  = true;
			close_file = false;
			recv_inflight = true;
			head = 0;
			tail = head;
			pending_bytes = 0;
			// leave data untouched
		}
	};

	int _listen_fd;
	io_uring _ring;

	std::array<connection, MAX_CONNECTIONS> _connections;

	unsigned int get_available_connection_index()
	{
		for (unsigned int i = 0; i < _connections.size(); i++)
		{
			if (!_connections[i].in_use)
				return i;
		}

		std::fputs("No available connection buffers\n", stderr);
		return MAX_CONNECTIONS;
	}

	bool prep_close(unsigned int connection_index)
	{
		connection &conn = _connections[connection_index];
		conn.in_use = false;

		io_uring_sqe *close_sqe = io_uring_get_sqe(&_ring);
		if (!close_sqe)
		{
			std::fputs("Could not create new submission queue entry for accept\n", stderr);
			return false;
		}
		io_uring_prep_close_direct(close_sqe, static_cast<unsigned int>(conn.fd));
		io_uring_sqe_set_data64(close_sqe, std::bit_cast<__u64>(sqe_data { sqe_data::operation_type::CLOSE, connection_index }));

		return true;
	}

	bool prep_recv(unsigned int connection_index)
	{
		connection &conn = _connections[connection_index];

		io_uring_sqe *read_sqe = io_uring_get_sqe(&_ring);
		if (!read_sqe)
		{
			std::fputs("Could not create new submission queue entry for recv\n", stderr);
			return false;
		}

		size_t length_to_end = conn.data.size() - conn.tail;
		size_t bytes_to_read = conn.tail >= conn.head ? length_to_end : conn.head - conn.tail;

		io_uring_prep_recv(read_sqe, conn.fd, &conn.data[conn.tail], bytes_to_read, 0);
		io_uring_sqe_set_data64(read_sqe, std::bit_cast<__u64>(sqe_data { sqe_data::operation_type::RECV, connection_index }));
		read_sqe->flags |= IOSQE_FIXED_FILE;

		conn.recv_inflight = true;
		return true;
	}

	bool prep_send(unsigned int connection_index)
	{
		connection &conn = _connections[connection_index];

		io_uring_sqe *send_sqe = io_uring_get_sqe(&_ring);
		if (!send_sqe)
		{
			std::fputs("Could not create new submission queue entry for send\n", stderr);
			return false;
		}

		size_t length_to_end = conn.data.size() - conn.head;

		io_uring_prep_send(send_sqe, conn.fd, &conn.data[conn.head], std::min(length_to_end, conn.pending_bytes), 0);
		io_uring_sqe_set_data64(send_sqe, std::bit_cast<__u64>(sqe_data { sqe_data::operation_type::SEND, connection_index }));
		send_sqe->flags |= IOSQE_FIXED_FILE;

		return true;
	}

	bool handle_accept_completion(io_uring_cqe *cqe)
	{
		int client_fd = cqe->res;
		if (client_fd < 0)
		{
			std::fprintf(stderr, "Failed to accept a client connection: %s\n", strerror(-client_fd));
			return false;
		}

		// Test multi-shot is still triggering
		if (!(cqe->flags & IORING_CQE_F_MORE))
		{
			// TODO: resubmit multi-shot accept?
			std::fputs("IORING_CQE_F_MORE not set on accept completion\n", stderr);
		}

		auto connection_index = get_available_connection_index();
		if (connection_index == MAX_CONNECTIONS)
		{
			//TODO:
			return false;
		}

		_connections[connection_index].prepare_for_reuse(client_fd);
		prep_recv(connection_index);
		return true;
	}

	bool handle_send_completion(io_uring_cqe *cqe, unsigned int connection_index)
	{
		connection &conn = _connections[connection_index];
		int bytes_written = cqe->res;

		if (bytes_written < 0)
		{
			std::fprintf(stderr, "Error sending bytes: %s\n", strerror(-cqe->res));
			prep_close(connection_index);
			return false;
		}

		conn.pending_bytes -= static_cast<size_t>(bytes_written);
		if (conn.pending_bytes > 0)
		{
			prep_send(connection_index);
		}

		if (!conn.recv_inflight)
		{
			prep_recv(connection_index);
		}

		if (conn.pending_bytes == 0 && conn.close_file)
		{
			prep_close(connection_index);
		}

		return true;
	}

	bool handle_recv_completion(io_uring_cqe *cqe, unsigned int connection_index)
	{
		connection &conn = _connections[connection_index];
		conn.recv_inflight = false;

		int bytes_read = cqe->res;

		// Error
		if (bytes_read < 0)
		{
			std::fprintf(stderr, "Error reading bytes: %s\n", strerror(-bytes_read));
			prep_close(connection_index);
			return false;
		}
		// EOF
		else if (bytes_read == 0)
		{
			conn.close_file = true;
			if (conn.pending_bytes == 0)
			{
				prep_close(connection_index);
			}
		}
		// (more) data was read
		else
		{
			conn.pending_bytes += static_cast<size_t>(bytes_read);
			prep_send(connection_index);
			if (conn.pending_bytes < conn.data.size())
			{
				prep_recv(connection_index);
			}
		}

		return true;
	}

	bool handle_close_completion(io_uring_cqe *cqe)
	{
		if (cqe->res < 0)
		{
			std::fprintf(stderr, "Failed to close a client connection: %s\n", strerror(-cqe->res));
			return false;
		}

		return true;
	}

public:
	uring_server(int listen_fd) : _listen_fd(listen_fd) {};
	~uring_server()
	{
		io_uring_queue_exit(&_ring);
	}

	bool initialize()
	{
		int queue_init_result = io_uring_queue_init(QUEUE_DEPTH, &_ring,
											  IORING_SETUP_DEFER_TASKRUN | IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_SUBMIT_ALL);
		if (queue_init_result < 0)
		{
			std::fprintf(stderr, "Could not initialize io_uring: %s\n", strerror(-queue_init_result));
			return false;
		}

		int register_files_result = io_uring_register_files_sparse(&_ring, MAX_CONNECTIONS + 1);
		if (register_files_result < 0)
		{
			std::fprintf(stderr, "Could not register a file table for io_uring: %s\n", strerror(-register_files_result));
			return false;
		}

		int register_ring_fd_result = io_uring_register_ring_fd(&_ring);
		if (register_ring_fd_result < 0)
		{
			std::fprintf(stderr, "Could not register io_uring ring file descriptor: %s\n", strerror(-register_ring_fd_result));
			return false;
		}

		io_uring_sqe *accept_sqe = io_uring_get_sqe(&_ring);
		if (!accept_sqe)
		{
			std::fputs("Could not create new submission queue entry for accept\n", stderr);
			return false;
		}
		io_uring_prep_multishot_accept_direct(accept_sqe, _listen_fd, nullptr, nullptr, 0);
		io_uring_sqe_set_data64(accept_sqe, std::bit_cast<__u64>(sqe_data {sqe_data::operation_type::ACCEPT, 0} ));

		return true;
	}

	bool iteration()
	{
		unsigned completions_handled = 0;
		io_uring_cqe *cqe;
		unsigned cq_head;

		// TODO: is '1' really the best?
		int submit_wait_result = io_uring_submit_and_wait(&_ring, 1);
		if (submit_wait_result < 0)
		{
			std::fprintf(stderr, "Could not submit and wait for io_uring completions: %s\n", strerror(-submit_wait_result));
			return false;
		}

		io_uring_for_each_cqe(&_ring, cq_head, cqe)
		{
			sqe_data data = std::bit_cast<sqe_data>(io_uring_cqe_get_data64(cqe));

			switch (data.operation)
			{
				case sqe_data::operation_type::ACCEPT:
				{
					handle_accept_completion(cqe);
					break;
				}
				case sqe_data::operation_type::RECV:
				{
					handle_recv_completion(cqe, data.connection_index);
					break;
				}
				case sqe_data::operation_type::SEND:
				{
					handle_send_completion(cqe, data.connection_index);
					break;
				}
				case sqe_data::operation_type::CLOSE:
				{
					handle_close_completion(cqe);
					break;
				}
				default:
				{
					std::fputs("Unknown operation type\n", stderr);
				}
			}

			completions_handled++;
		}

		io_uring_cq_advance(&_ring, completions_handled);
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

	EchoServer::sockaddr_config socket_config;
	if (!EchoServer::parse_sockaddr_args(argv[1], argv[2], socket_config)) return 2;

	int socket_fd = EchoServer::open_socket(socket_config);
	if (socket_fd == -1) return 3;

	if (!EchoServer::bind_and_listen(socket_config, socket_fd)) return 4;

	uring_server server {socket_fd};
	if (!server.initialize()) return 5;

	if (!register_signal_handler()) return 6;

	while (keep_running)
	{
		server.iteration();
	}

	EchoServer::close_socket(socket_fd, socket_config);
	return 0;
}
