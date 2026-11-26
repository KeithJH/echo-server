#include <atomic>
#include <chrono>
#include <cstdio>
#include <netinet/in.h>
#include <stop_token>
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

std::atomic<int> num_requests{0};

union sockaddr_union
{
	sockaddr_in inet_server_address;
	sockaddr_un unix_server_address;
};
sockaddr_union server_address;
int socket_domain;
size_t num_bytes_to_send;

bool test_server_response(std::stop_token, bool );
void request_loop(std::stop_token);
void long_request_loop(std::stop_token);

int main(int argc, char **argv)
{
	// Parse arguments
	if (argc < 3)
	{
		::printf("Usage: echo-client <socket_type> <argument> [send_message_size]\n");
		::printf("echo-client inet <port>\n");
		::printf("echo-client unix <path>\n");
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
		::printf("Connecting with 'inet' on port %d\n", port);
		break;
	}

	case 'u':
	case 'U':
	{
		socket_domain = AF_UNIX;
		server_address.unix_server_address.sun_family = AF_UNIX;

		strcpy(server_address.unix_server_address.sun_path, &argv[2][0]);
		::printf("Connecting with 'unix' on file %s\n", &argv[2][0]);
		break;
	}

	default:
	{
		::printf("Unknown socket type\n");
		return 1;
	}
	}

	// TODO: Fail more gracefully with size of 0
	num_bytes_to_send = 1024;
	if (argc > 3)
	{
		num_bytes_to_send = std::max(MAX_MESSAGE_SIZE, static_cast<size_t>(std::atoi(&argv[2][0])));
	}
	::printf("Message size set to %zu (Max: %zu)\n\n", num_bytes_to_send, MAX_MESSAGE_SIZE);


	// Initial worker threads
	std::vector<std::jthread> request_threads;
	//request_threads.emplace_back(long_request_loop);
	for (int i = 0; i < 16; i++)
	{
		request_threads.emplace_back(request_loop);
	}

	auto time_begin = std::chrono::steady_clock::now();
	num_requests = 0;

	while (true)
	{
		::printf("%zu Threads\n", request_threads.size());
		for (int i = 0; i < 15; i++)
		{
			using namespace std::literals;
			std::this_thread::sleep_for(2000ms);

			int number_of_runs = num_requests.exchange(0);
			auto time_end = std::chrono::steady_clock::now();

			auto time_diff = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_begin).count();
			double rps = (number_of_runs * 1000) / static_cast<double>(time_diff);
			::printf("RPS: %f\n", rps);

			time_begin = time_end;
		}

		// Ramp up worker threads, if desired
		//request_threads.emplace_back(request_loop);
	}

	return 0;
}

void long_request_loop(std::stop_token stoken)
{
	while (!stoken.stop_requested())
	{
		test_server_response(stoken, true);
		num_requests++;
	}
}

void request_loop(std::stop_token stoken)
{
	while (!stoken.stop_requested())
	{
		test_server_response(stoken, false);
		num_requests++;
	}
}

bool test_server_response(std::stop_token stoken, bool keepAlive)
{
	int socketFd = ::socket(socket_domain, SOCK_STREAM, 0);
	if (socketFd == -1)
	{
		::puts("Could not create client socket\n");
		return false;
	}

	int connectResult = ::connect(socketFd, reinterpret_cast<sockaddr *>(&server_address),
							   socket_domain == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_un));
	if (connectResult == -1)
	{
		::puts("Could not connect to server\n");
		return false;
	}

	size_t writtenBytes{0};
	do
	{
		while (writtenBytes < num_bytes_to_send)
		{
			ssize_t partialWrittenBytes =
				::send(socketFd, &message[0] + writtenBytes, num_bytes_to_send - writtenBytes, 0);
			if (partialWrittenBytes <= 0)
			{
				::puts("Failed to send bytes to client\n");
				return false;
			}

			writtenBytes += static_cast<size_t>(partialWrittenBytes);
		}

		message_buffer receive_buffer;

		size_t readBytes = 0;
		while (readBytes < num_bytes_to_send)
		{
			auto newBytes = ::recv(socketFd, &receive_buffer[0], receive_buffer.size(), 0);
			if (newBytes < 0)
			{
				::puts("Failed to recv bytes from the client\n");
				::close(socketFd);
				return false;
			}

#if 1
			for (size_t i = 0; i < static_cast<size_t>(newBytes); i++)
			{
				if (receive_buffer[i] != message[i + readBytes])
				{
					::puts("Something was wrong with the contents of the message echo'd back!\n");
					::close(socketFd);
					return false;
				}
			}
#endif

			readBytes += static_cast<size_t>(newBytes);
		}

		if (readBytes != num_bytes_to_send)
		{
			::puts("Something was wrong with the length of the message echo'd back!\n");
			::close(socketFd);
			return false;
		}
	}
	while (keepAlive && !stoken.stop_requested());

	::close(socketFd);
	return true;
}
