#pragma once

#include <array>
#include <cstddef>
#include <liburing.h>
#include <optional>
namespace EchoServer {
class uring_server
{
	static constexpr unsigned int QUEUE_DEPTH = 100;
	static constexpr unsigned int MAX_CONNECTIONS = 50;

	static constexpr unsigned short BUFFER_COUNT = 128;
	static constexpr int BUFFER_GID = 1;
	static constexpr unsigned int BUFFER_SIZE = 1024 * 2;
	typedef std::array<std::byte, BUFFER_SIZE> buffer;

	struct buffer_node
	{
		std::optional<unsigned short> next_buffer_id {std::nullopt};
		size_t head {0};
		size_t pending_bytes {0};
		buffer data;

		void prepare_for_reuse();
	};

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
		bool eof {false};
		bool file_closed {false};
		int fd;
		std::optional<unsigned short> head_buffer_id {std::nullopt};
		std::optional<unsigned short> tail_buffer_id {std::nullopt};

		void prepare_for_reuse(int new_fd);
	};

	int _listen_fd;
	io_uring _ring;
	io_uring_buf_ring *_buf_ring;

	std::array<connection, MAX_CONNECTIONS> _connections;
	std::array<buffer_node, BUFFER_COUNT> _buffers;

	unsigned int get_available_connection_index();
	void reuse_buffer(unsigned short buffer_id);

	bool prep_close(unsigned int connection_index);
	bool prep_recv(unsigned int connection_index);
	bool prep_send(unsigned int connection_index);

	bool handle_accept_completion(io_uring_cqe *cqe);
	bool handle_send_completion(io_uring_cqe *cqe, unsigned int connection_index);
	bool handle_recv_completion(io_uring_cqe *cqe, unsigned int connection_index);
	bool handle_close_completion(io_uring_cqe *cqe);

public:
	uring_server(int listen_fd);
	~uring_server();

	bool initialize();
	bool iteration();
};
}
