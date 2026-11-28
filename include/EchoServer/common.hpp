#pragma once

#include <netinet/in.h>
#include <string_view>
#include <sys/un.h>

namespace EchoServer
{
	union sockaddr_union
	{
		sockaddr_in inet_server_address;
		sockaddr_un unix_server_address;
	};
	struct sockaddr_config
	{
		int socket_domain;
		sockaddr_union server_address;
	};

	void arg_to_inet_config(const std::string_view arg, sockaddr_config &config);
	void arg_to_unix_config(const std::string_view arg, sockaddr_config &config);

	bool parse_sockaddr_args(const std::string_view socket_domain, const std::string_view socket_arg, sockaddr_config &config);

	int open_socket(sockaddr_config &config);
	bool close_socket(int fd, sockaddr_config &config);
	bool connect_socket(int fd, sockaddr_config &config);
}
