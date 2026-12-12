#include "EchoServer/uring_server.hpp"
#include <cstdio>
#include <cstring>
#include <errno.h>

namespace EchoServer {
void uring_server::connection::prepare_for_reuse(int new_fd)
{
	fd = new_fd;

	in_use  = true;
	eof = false;
	file_closed = false;
	head_buffer_id.reset();
	tail_buffer_id.reset();
}

void uring_server::buffer_node::prepare_for_reuse()
{
	next_buffer_id.reset();
	head = 0;
	pending_bytes = 0;
	// leave data untouched
}

unsigned int uring_server::get_available_connection_index()
{
	for (unsigned int i = 0; i < _connections.size(); i++)
	{
		if (!_connections[i].in_use)
			return i;
	}

	std::fputs("No available connection buffers\n", stderr);
	return MAX_CONNECTIONS;
}

bool uring_server::prep_close(unsigned int connection_index)
{
	connection &conn = _connections[connection_index];
	conn.in_use = false;

	// Close was already processed
	if (conn.file_closed)
		return true;

	// TODO: Advance all at once instead of one-by-one
	auto buffer_id = conn.head_buffer_id;
	while (buffer_id.has_value())
	{
		buffer_id = _buffers[*buffer_id].next_buffer_id;
		reuse_buffer(*buffer_id);
	}

	io_uring_sqe *close_sqe = io_uring_get_sqe(&_ring);
	if (!close_sqe)
	{
		std::fputs("Could not create new submission queue entry for accept\n", stderr);
		return false;
	}
	io_uring_prep_close_direct(close_sqe, static_cast<unsigned int>(conn.fd));
	io_uring_sqe_set_data64(close_sqe, std::bit_cast<__u64>(sqe_data { sqe_data::operation_type::CLOSE, connection_index }));

	conn.file_closed = true;
	return true;
}

bool uring_server::prep_recv(unsigned int connection_index)
{
	connection &conn = _connections[connection_index];

	io_uring_sqe *read_sqe = io_uring_get_sqe(&_ring);
	if (!read_sqe)
	{
		std::fputs("Could not create new submission queue entry for recv\n", stderr);
		return false;
	}

	io_uring_prep_recv(read_sqe, conn.fd, nullptr, BUFFER_SIZE, 0);
	io_uring_sqe_set_data64(read_sqe, std::bit_cast<__u64>(sqe_data { sqe_data::operation_type::RECV, connection_index }));
	read_sqe->flags |= IOSQE_FIXED_FILE;
	read_sqe->flags |= IOSQE_BUFFER_SELECT;
	read_sqe->buf_group = BUFFER_GID;

	return true;
}

bool uring_server::prep_send(unsigned int connection_index)
{
	connection &conn = _connections[connection_index];

	if (!conn.head_buffer_id.has_value())
	{
		std::fputs("Cannot prepare a send request with no buffer in the queue!\n", stderr);
		return false;
	}

	io_uring_sqe *send_sqe = io_uring_get_sqe(&_ring);
	if (!send_sqe)
	{
		std::fputs("Could not create new submission queue entry for send\n", stderr);
		return false;
	}

	buffer_node &bnode = _buffers[*conn.head_buffer_id];
	std::byte *buffer_start = &bnode.data[bnode.head];

	io_uring_prep_send(send_sqe, conn.fd, buffer_start, bnode.pending_bytes, 0);
	io_uring_sqe_set_data64(send_sqe, std::bit_cast<__u64>(sqe_data { sqe_data::operation_type::SEND, connection_index }));
	send_sqe->flags |= IOSQE_FIXED_FILE;

	return true;
}

bool uring_server::handle_accept_completion(io_uring_cqe *cqe)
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

void uring_server::reuse_buffer(unsigned short buffer_id)
{
	// Add buffer back to ring
	std::byte *buffer_start = &_buffers[buffer_id].data[0];

	io_uring_buf_ring_add(_buf_ring, buffer_start, BUFFER_SIZE,
					   buffer_id, io_uring_buf_ring_mask(BUFFER_COUNT), 0);
	io_uring_buf_ring_advance(_buf_ring, 1);
}

bool uring_server::handle_send_completion(io_uring_cqe *cqe, unsigned int connection_index)
{
	connection &conn = _connections[connection_index];
	int bytes_written = cqe->res;

	if (bytes_written < 0)
	{
		std::fprintf(stderr, "Error sending bytes: %s\n", strerror(-cqe->res));
		prep_close(connection_index);
		return false;
	}

	if (!conn.head_buffer_id.has_value())
	{
		std::fputs("Send completed but there is no buffer?\n", stderr);
		prep_close(connection_index);
		return false;
	}

	buffer_node &bnode = _buffers[*conn.head_buffer_id];

	bnode.head += static_cast<size_t>(bytes_written);
	bnode.pending_bytes -= static_cast<size_t>(bytes_written);

	// There's still data in the current buffer
	if (bnode.pending_bytes > 0)
	{
		prep_send(connection_index);
	}
	// Current buffer was drained
	else
	{
		// Always add the buffer back
		reuse_buffer(*conn.head_buffer_id);

		// Start sending the next buffer
		conn.head_buffer_id = bnode.next_buffer_id;
		if (conn.head_buffer_id.has_value())
		{
			prep_send(connection_index);
		}
		// No buffers left and receive marked EOF
		else if (conn.eof)
		{
			prep_close(connection_index);
		}
		// Waiting on another receive to restart sending
	}

	return true;
}

bool uring_server::handle_recv_completion(io_uring_cqe *cqe, unsigned int connection_index)
{
	connection &conn = _connections[connection_index];

	int bytes_read = cqe->res;

	// Error
	if (bytes_read < 0)
	{
		std::fprintf(stderr, "Error reading bytes: %s\n", strerror(-bytes_read));
		if (bytes_read == -ENOBUFS)
		{
			// TODO: We might be able to be smarter than just starting another receive
			prep_recv(connection_index);
			return false;
		}
		else
		{
			prep_close(connection_index);
			return false;
		}
	}
	// EOF
	else if (bytes_read == 0)
	{
		conn.eof = true;

		// Close the file immediately if there is no send in progress
		if (!conn.head_buffer_id.has_value())
		{
			prep_close(connection_index);
		}
	}
	// (more) data was read
	else
	{
		if (!(cqe->flags & IORING_CQE_F_BUFFER))
		{
			std::fputs("Encountered receive operation without buffer specified\n", stderr);
			prep_close(connection_index);
		}

		auto buffer_id = cqe->flags >> IORING_CQE_BUFFER_SHIFT;

		buffer_node &curr_buffer = _buffers[buffer_id];
		curr_buffer.prepare_for_reuse();
		curr_buffer.pending_bytes = static_cast<size_t>(bytes_read);

		// This is the only buffer in this connection's queue
		if (!conn.head_buffer_id.has_value())
		{
			conn.head_buffer_id = buffer_id;
			conn.tail_buffer_id = buffer_id;

			// No pending buffers means no sends are in progress
			prep_send(connection_index);
		}
		// Add this to the end of the queue
		else
		{
			buffer_node &tail = _buffers[*conn.tail_buffer_id];
			tail.next_buffer_id = buffer_id;
			conn.tail_buffer_id = buffer_id;
		}

		prep_recv(connection_index);
	}

	return true;
}

bool uring_server::handle_close_completion(io_uring_cqe *cqe)
{
	if (cqe->res < 0)
	{
		std::fprintf(stderr, "Failed to close a client connection: %s\n", strerror(-cqe->res));
		return false;
	}

	return true;
}

uring_server::uring_server(int listen_fd) : _listen_fd(listen_fd) {};
uring_server::~uring_server()
{
	io_uring_queue_exit(&_ring);
	io_uring_free_buf_ring(&_ring, _buf_ring, BUFFER_COUNT, BUFFER_GID);
}

bool uring_server::initialize()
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

	int setup_buf_ring_result;
	_buf_ring = io_uring_setup_buf_ring(&_ring, BUFFER_COUNT, BUFFER_GID, 0, &setup_buf_ring_result);
	if (!_buf_ring)
	{
		std::fprintf(stderr, "Could not setup buffer ring for io_uring: %s\n", strerror(-setup_buf_ring_result));
		return false;
	}

	for (unsigned short i = 0; i < BUFFER_COUNT; i++)
	{
		std::byte *buffer_start = &_buffers[i].data[0];
		io_uring_buf_ring_add(_buf_ring, buffer_start, BUFFER_SIZE,
						i, io_uring_buf_ring_mask(BUFFER_COUNT), i);
	}
	io_uring_buf_ring_advance(_buf_ring, BUFFER_COUNT);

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

bool uring_server::iteration()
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
}
