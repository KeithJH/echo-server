#include <EchoServer/Logger.hpp>
#include <EchoServer/SocketClient.hpp>
#include <EchoServer/SocketServer.hpp>
#include <array>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <liburing/io_uring.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <liburing.h>

union sockaddr_union
{
	sockaddr_in inet_server_address;
	sockaddr_un unix_server_address;
};
sockaddr_union server_address;
int socket_domain;

constexpr size_t BUFFER_SIZE = 1024;
constexpr size_t BUFFER_COUNT = 100;

struct Buffer
{
	enum Type { None, Recv, Send };
	Type type;
	int client_fd;
	int bytes_read;
	int bytes_written;
	std::array<std::byte, BUFFER_SIZE> buffer;
};
std::array<Buffer, BUFFER_COUNT> buffers;

size_t get_free_buffer_index()
{
	for (size_t i = 0; i < buffers.size(); i++)
	{
		if (buffers[i].type == Buffer::Type::None)
		{
			return i;
		}
	}

	std::puts("Ran out of buffers\n");
	return BUFFER_COUNT;
}

int main(int argc, char **argv)
{
	if (argc < 3)
	{
		std::puts("Usage: echo-server <socket_type> <argument>\n");
		std::puts("echo-server inet <port>\n");
		std::puts("echo-server unix <path>\n");
		return 1;
	}

	switch (argv[1][0])
	{
		case 'i':
		case 'I':
		{
			socket_domain = AF_INET;
			unsigned short port = static_cast<unsigned short>(atoi(&argv[2][0]));
			server_address.inet_server_address.sin_family = AF_INET;
			server_address.inet_server_address.sin_port = htons(port);
			server_address.inet_server_address.sin_addr.s_addr = INADDR_ANY;
			break;
		}

		case 'u':
		case 'U':
		{
			socket_domain = AF_UNIX;
			server_address.unix_server_address.sun_family = AF_UNIX;

			strcpy(server_address.unix_server_address.sun_path, &argv[2][0]);
			break;
		}

		default:
		{
			std::puts("Unknown socket type\n");
			return 1;
		}
	}

	int socketFd = ::socket(socket_domain, SOCK_STREAM, 0);
	if (socketFd == -1)
	{
		std::puts("Could not create server socket\n");
		return 1;
	}

	if (::bind(socketFd, reinterpret_cast<sockaddr *>(&server_address),
			socket_domain == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_un)) == -1)
	{
		std::puts("Could not bind to server socket\n");
		return 1;
	}

	if (::listen(socketFd, 4096) == -1)
	{
		std::puts("Could not listen on server socket\n");
		return 1;
	}

	io_uring ring;

	// Setup io_uring
	// TODO: queue depth
	//int result = io_uring_queue_init(BUFFER_COUNT, &ring, IORING_SETUP_SINGLE_ISSUER|IORING_SETUP_DEFER_TASKRUN|IORING_SETUP_SUBMIT_ALL);
	int result = io_uring_queue_init(BUFFER_COUNT, &ring, IORING_SETUP_SINGLE_ISSUER|IORING_SETUP_COOP_TASKRUN|IORING_SETUP_SUBMIT_ALL);
	if (result < 0)
	{
		std::puts("Could not initialize io_uring\n");
		return result;
	}

	// TODO: multishot and extract
	auto accept_sqe = io_uring_get_sqe(&ring);;
	//io_uring_prep_accept(accept_sqe, socketFd, nullptr, nullptr, 0);
	io_uring_prep_multishot_accept(accept_sqe, socketFd, nullptr, nullptr, 0);
	io_uring_sqe_set_data(accept_sqe, nullptr);
	//io_uring_submit(&ring);

	while (true)
	{
		unsigned cqes_handled = 0;
		io_uring_cqe *cqe;
		unsigned cq_head;

		int submit_wait_result = io_uring_submit_and_wait(&ring, 1);
		if (submit_wait_result < 0)
		{
			std::puts("Error on submit and wait\n");
			continue;
		}

		io_uring_for_each_cqe(&ring, cq_head, cqe)
		{
			void *data = io_uring_cqe_get_data(cqe);

			// Accept operation completed
			if (data == nullptr)
			{
				int client_fd = cqe->res;
				if (client_fd == -1)
				{
					std::puts("Failed to accept a client connection\n");
					cqes_handled++;
					continue;
				}
				
				auto buffer_index = get_free_buffer_index();
				if (buffer_index >= BUFFER_COUNT)
				{
					return 1;
				}

				std::byte *buffer = buffers[buffer_index].buffer.data();
				buffers[buffer_index].type = Buffer::Type::Recv;
				buffers[buffer_index].client_fd = client_fd;
				buffers[buffer_index].bytes_read = 0;
				buffers[buffer_index].bytes_written = 0;

				// TODO: verify not nullptr sqe
				auto read_sqe = io_uring_get_sqe(&ring);
				io_uring_sqe_set_data(read_sqe, &buffers[buffer_index]);
				io_uring_prep_recv(read_sqe, client_fd, buffer, BUFFER_SIZE, 0);
			}
			else
			{
				Buffer *buffer = static_cast<Buffer *>(data);

				// Read operation completed
				if (buffer->type == Buffer::Type::Recv)
				{
					int bytes_read = cqe->res;

					// Error state
					if (bytes_read < 0)
					{
						std::puts("Error reading bytes\n");
					}

					// Error or EOF
					if (bytes_read <= 0)
					{
						//std::printf("Closing file %d\n", buffer->client_fd);
						// TODO: close file, requires better handling for accept vs close
						//auto close_sqe = io_uring_get_sqe(&ring);
						//io_uring_prep_close(close_sqe, buffer->client_fd);
						if (::close(buffer->client_fd) == -1)
						{
							std::puts("Error closing client\n");
						}

						buffer->type = Buffer::Type::None;
						buffer->bytes_read = 0;
						buffer->bytes_written = 0;
						buffer->client_fd = -10;

						cqes_handled++;
						continue;
					}
					// Bytes are read
					else
					{
						buffer->type = Buffer::Type::Send;
						buffer->bytes_read = bytes_read;
						buffer->bytes_written = 0;

						auto write_sqe = io_uring_get_sqe(&ring);
						io_uring_sqe_set_data(write_sqe, buffer);
						io_uring_prep_send(write_sqe, buffer->client_fd, buffer->buffer.data(), static_cast<size_t>(bytes_read), 0);
					}
				}
				// Write operation completed
				else
				{
					int partial_bytes_written = cqe->res;

					// Error state
					if (partial_bytes_written < 0)
					{
						std::puts("Error writting bytes\n");
						//std::printf("writing file %d\n", buffer->client_fd);

						// TODO: what to do
						cqes_handled++;
						continue;
					}

					buffer->bytes_written += partial_bytes_written;

					// Still have more to write from last read
					if (buffer->bytes_written < buffer->bytes_read)
					{
						auto write_sqe = io_uring_get_sqe(&ring);
						io_uring_sqe_set_data(write_sqe, buffer);
						io_uring_prep_send(write_sqe, buffer->client_fd, buffer->buffer.data() + buffer->bytes_written, static_cast<size_t>(buffer->bytes_read - buffer->bytes_written), 0);
					}
					// Writes finished, read more
					else
					{
						// reuse same buffer, but reset stats
						buffer->type = Buffer::Type::Recv;
						buffer->bytes_read = 0;
						buffer->bytes_written = 0;

						auto read_sqe = io_uring_get_sqe(&ring);
						io_uring_sqe_set_data(read_sqe, buffer);
						io_uring_prep_recv(read_sqe, buffer->client_fd, buffer->buffer.data(), BUFFER_SIZE, 0);
					}
				}
			}

			cqes_handled++;
		}
		io_uring_cq_advance(&ring, cqes_handled);
	}

	if (::close(socketFd) == -1)
	{
		std::puts("Could not close server socket\n");
	}
	else
	{
		std::puts("Server socket closed\n");
	}

	io_uring_queue_exit(&ring);

	return 0;
}
