#include <atomic>
#include <chrono>
#include <cstdio>
#include <netinet/in.h>
#include <stop_token>
#include <sys/socket.h>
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

bool test_server_response(std::stop_token, bool );
void request_loop(std::stop_token);
void long_request_loop(std::stop_token);

int main([[maybe_unused]] int argc, [[maybe_unused]] char **argv)
{
	using namespace std::literals;

	// Initial worker threads
	std::vector<std::jthread> request_threads;
	request_threads.emplace_back(long_request_loop);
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
	int socketFd = ::socket(AF_INET, SOCK_STREAM, 0);
	if (socketFd == -1)
	{
		::puts("Could not create client socket\n");
		return false;
	}

	unsigned int address = INADDR_ANY;
	unsigned short port = 8080;

	sockaddr_in serverAddress{};
	serverAddress.sin_family = AF_INET;
	serverAddress.sin_port = htons(port);
	serverAddress.sin_addr.s_addr = address;

	auto connectResult = ::connect(socketFd, reinterpret_cast<sockaddr *>(&serverAddress), sizeof(serverAddress));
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
