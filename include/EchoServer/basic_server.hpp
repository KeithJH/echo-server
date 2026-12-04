#pragma once

namespace EchoServer
{
class basic_server
{
	int _socket_fd;

public:
	basic_server(int socket_fd);
	bool initialize();
	bool iteration();
};
}
