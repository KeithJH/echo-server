#include "EchoServer/common.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <sys/socket.h>
#include <unistd.h>

namespace EchoServer
{
	void arg_to_inet_config(const std::string_view arg, sockaddr_config &config)
	{
		unsigned short port = static_cast<unsigned short>(std::atoi(arg.begin()));

		config.server_address.inet_server_address.sin_family = AF_INET;
		config.server_address.inet_server_address.sin_port = htons(port);
		config.server_address.inet_server_address.sin_addr.s_addr = INADDR_ANY;

		std::printf("Connecting with 'inet' on port %d\n", port);
	}

	void arg_to_unix_config(const std::string_view arg, sockaddr_config &config)
	{
		config.server_address.unix_server_address.sun_family = AF_UNIX;

		strcpy(config.server_address.unix_server_address.sun_path, arg.begin());
		std::printf("Connecting with 'unix' on file %s\n", arg.begin());
	}

	bool parse_sockaddr_args(const std::string_view socket_domain, const std::string_view socket_arg, sockaddr_config &config)
	{
		switch (socket_domain[0])
		{
			case 'i':
			case 'I':
			{
				arg_to_inet_config(socket_arg, config);
				break;
			}

			case 'u':
			case 'U':
			{
				arg_to_unix_config(socket_arg, config);
				break;
			}

			default:
			{
				std::fputs("Unknown socket type\n", stderr);
				return false;
			}
		}

		return true;
	}

	bool bind_and_listen(sockaddr_config &config, int fd, int backlog)
	{
		if (::bind(fd, reinterpret_cast<sockaddr *>(&config.server_address),
				config.server_address.socket_domain == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_un)) == -1)
		{
			std::perror("Could not bind to server socket");
			return false;
		}

		if (::listen(fd, backlog) == -1)
		{
			std::perror("Could not listen on server socket");
			return false;
		}

		return true;
	}

	int open_socket(sockaddr_config &config, bool is_nonblock)
	{
		int fd = ::socket(config.server_address.socket_domain,
					SOCK_STREAM | (is_nonblock ? SOCK_NONBLOCK : 0), 0);
		if (fd == -1)
		{
			std::perror("Could not create socket from config");
		}

		return fd;
	}

	bool close_socket(int fd, sockaddr_config &config)
	{
		if (::close(fd) == -1)
		{
			std::perror("Could not close server socket");
			return false;
		}
		else
		{
			std::puts("Server socket closed\n");
		}

		if (config.server_address.socket_domain == AF_UNIX)
		{
			::unlink(config.server_address.unix_server_address.sun_path);
		}

		return true;
	}

	bool connect_socket(int fd, sockaddr_config &config)
	{
		int result = ::connect(fd, reinterpret_cast<sockaddr *>(&config.server_address),
								   config.server_address.socket_domain == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_un));
		if (result == -1)
		{
			std::perror("Could not connect to socket");
			return false;
		}

		return true;
	}

	int connect_socket_result(int fd, sockaddr_config &config)
	{
		int result = ::connect(fd, reinterpret_cast<sockaddr *>(&config.server_address),
								   config.server_address.socket_domain == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_un));
		if (result == -1)
		{
			return -errno;
		}

		return result;
	}
}
