#include <atomic>
#include <chrono>
#include <cstdio>
#include <netinet/in.h>
#include <stop_token>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

static constexpr std::string_view message = R"(
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
)";

std::atomic<int> num_requests{0};

union sockaddr_union
{
	sockaddr_in inet_server_address;
	sockaddr_un unix_server_address;
};
sockaddr_union server_address;
int socket_domain;

bool test_server_response(std::stop_token, bool );
void request_loop(std::stop_token);
void long_request_loop(std::stop_token);

int main(int argc, char **argv)
{
	// Parse arguments
	if (argc < 3)
	{
		::printf("Usage: echo-client <socket_type> <argument>\n");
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
		::printf("Unknown socket type\n");
		return 1;
	}
	}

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

	const char* sendBuffer = message.data();
	constexpr ssize_t sendBufferBytes = message.length();
	ssize_t writtenBytes{0};

	do
	{
		while (writtenBytes < sendBufferBytes)
		{
			ssize_t partialWrittenBytes =
				::send(socketFd, sendBuffer + writtenBytes, static_cast<size_t>(sendBufferBytes - writtenBytes), 0);
			if (partialWrittenBytes <= 0)
			{
				::puts("Failed to send bytes to client\n");
				return false;
			}

			writtenBytes += partialWrittenBytes;
		}

		char receiveBuffer[sendBufferBytes + 1];

		ssize_t readBytes = 0;
		while (readBytes < sendBufferBytes)
		{
			auto newBytes = ::recv(socketFd, receiveBuffer, sizeof(receiveBuffer), 0);

			//buffer[newBytes+1]=0;
			//::puts(buffer);

			readBytes += newBytes;
		}

		if (readBytes != sendBufferBytes)
		{
			::puts("Something was wrong with the message echo'd back!\n");
			::close(socketFd);
			return false;
		}
	}
	while (keepAlive && !stoken.stop_requested());

	::close(socketFd);
	return true;
}
