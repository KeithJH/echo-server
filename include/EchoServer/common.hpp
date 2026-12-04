#pragma once

#include <cerrno>
#include <netinet/in.h>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>

namespace EchoServer
{
	union sockaddr_union
	{
		sa_family_t socket_domain;
		sockaddr_in inet_server_address;
		sockaddr_un unix_server_address;
	};
	struct sockaddr_config
	{
		sockaddr_union server_address;
	};

	void arg_to_inet_config(const std::string_view arg, sockaddr_config &config);
	void arg_to_unix_config(const std::string_view arg, sockaddr_config &config);

	bool parse_sockaddr_args(const std::string_view socket_domain, const std::string_view socket_arg, sockaddr_config &config);

	bool bind_and_listen(EchoServer::sockaddr_config &config, int fd, int backlog = 4096);
	int open_socket(sockaddr_config &config, bool is_nonblock = false);
	bool close_socket(int fd, sockaddr_config &config);
	bool connect_socket(int fd, sockaddr_config &config);
	int connect_socket_result(int fd, sockaddr_config &config);

	static constexpr bool error_is_would_block(int err)
	{
#if EWOULDBLOCK == EAGAIN
		return err == EWOULDBLOCK;
#else
		return err == EWOULDBLOCK || err == EAGAIN;
#endif
	}

}
