#include <EchoServer/common.hpp>
#include <netinet/in.h>

bool InitializeUnixSocketServer()
{
	EchoServer::sockaddr_config config;
	if (!EchoServer::parse_sockaddr_args("unix", "sock", config)) return false;

	if (config.server_address.socket_domain != AF_UNIX) return false;

	int fd = EchoServer::open_socket(config);
	if (fd == -1) return false;

	return EchoServer::close_socket(fd, config);
}

bool InitializeInetSocketServer()
{
	EchoServer::sockaddr_config config;
	if (!EchoServer::parse_sockaddr_args("inet", "9090", config)) return false;

	if (config.server_address.socket_domain != AF_INET) return false;
	if (config.server_address.inet_server_address.sin_port != htons(9090)) return false;

	int fd = EchoServer::open_socket(config);
	if (fd == -1) return false;

	return EchoServer::close_socket(fd, config);
}

int main()
{
	if (!InitializeUnixSocketServer())
		return 1;

	if (!InitializeInetSocketServer())
		return 1;

	return 0;
}
