#include <chrono>
#include <cstdio>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>


static constexpr auto message = std::string("Hello Mom!\n");

bool test_server_response();
void time_server();

int main([[maybe_unused]] int argc, [[maybe_unused]] char **argv)
{
	while (true)
	{
		time_server();
	}

	return 0;
}

void time_server()
{
	auto time_begin = std::chrono::steady_clock::now();

	const int number_of_runs = 50'000;
	for (int i = 0; i < number_of_runs; i++)
	{
		test_server_response();
	}

	auto time_end = std::chrono::steady_clock::now();
	auto time_diff = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_begin).count();
	double rps = (number_of_runs * 1000) / static_cast<double>(time_diff);

	::printf("RPS: %f\n", rps);
}

bool test_server_response()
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

	const char* messageBuffer = message.data();
	ssize_t messageLength = message.length();
	ssize_t writtenBytes{0};

	while (writtenBytes < messageLength)
	{
		ssize_t partialWrittenBytes =
			::send(socketFd, messageBuffer + writtenBytes, static_cast<size_t>(messageLength - writtenBytes), 0);
		if (partialWrittenBytes <= 0)
		{
			::puts("Failed to send bytes to client\n");
			return false;
		}

		writtenBytes += partialWrittenBytes;
	}

	char buffer[256];

	ssize_t readBytes = 0;
	while (readBytes < messageLength)
	{
		auto newBytes = ::recv(socketFd, buffer, sizeof(buffer), 0);

		buffer[newBytes+1]=0;
		//::puts(buffer);

		readBytes += newBytes;
	}

	::close(socketFd);

	if (readBytes != messageLength)
	{
		::puts("Something was wrong with the message echo'd back!\n");
		return false;
	}

	return true;
}
