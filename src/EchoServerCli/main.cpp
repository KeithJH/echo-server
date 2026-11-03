#include <EchoServer/Logger.hpp>
#include <EchoServer/SocketClient.hpp>
#include <EchoServer/SocketServer.hpp>
#include <csignal>
#include <cstdio>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

union sockaddr_union
{
	sockaddr_in inet_server_address;
	sockaddr_un unix_server_address;
};
sockaddr_union server_address;
int socket_domain;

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

	char buffer[1 << 10];
	while (true)
	{
		int clientFd = ::accept(socketFd, nullptr, nullptr);
		if (clientFd == -1)
		{
			std::puts("Failed to accept a client connection\n");
			continue;
		}

		ssize_t readBytes;
		do
		{
			readBytes = ::recv(clientFd, buffer, sizeof(buffer), 0);

			ssize_t writtenBytes{0};
			while (writtenBytes < readBytes)
			{
				ssize_t partialWrittenBytes =
					::send(clientFd, buffer + writtenBytes, static_cast<size_t>(readBytes - writtenBytes), MSG_NOSIGNAL);
				if (partialWrittenBytes <= 0)
				{
					std::puts("Failed to send bytes to client\n");
					break;
				}

				writtenBytes += partialWrittenBytes;
			}
		} while (readBytes > 0);

		if (::close(clientFd) == -1)
		{
			std::puts("Could not close client socket\n");
		}
		else
		{
			//std::puts("Client socket closed\n");
		}
	}

	if (::close(socketFd) == -1)
	{
		std::puts("Could not close server socket\n");
	}
	else
	{
		std::puts("Server socket closed\n");
	}

	return 0;
}
