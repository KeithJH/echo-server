#include "EchoServer/common.hpp"
#include "EchoServer/basic_client.hpp"
#include "EchoServer/epoll_client.hpp"
#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <span>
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
constexpr message_buffer generated_message = gen_test_message_buffer();

void print_usage()
{
	std::puts("Usage: echo-client <socket_type> <argument> [send_message_size]\n");
	std::puts("echo-client inet <port>\n");
	std::puts("echo-client unix <path>\n");
}

std::atomic<bool> keep_running = true;
void signal_handler([[maybe_unused]] int signal)
{
	keep_running = false;
	std::puts("Interrupt received. Program will finish after current iteration.\n");
}

bool register_signal_handler()
{
	struct sigaction signal_action {};
	signal_action.sa_handler = signal_handler;
	if (sigaction(SIGINT, &signal_action, NULL) == -1)
	{
		std::perror("Could not register signal handler");
		return false;
	}

	return true;
}

int main(int argc, char **argv)
{
	// Parse arguments
	if (argc < 3)
	{
		print_usage();
		return 1;
	}

	EchoServer::sockaddr_config socket_config;
	if (!EchoServer::parse_sockaddr_args(argv[1], argv[2], socket_config)) return 2;

	size_t num_bytes_to_send = 1024;
	if (argc > 3)
	{
		num_bytes_to_send = std::min(MAX_MESSAGE_SIZE, static_cast<size_t>(std::atoi(&argv[3][0])));
	}
	std::printf("Message size set to %zu (Max: %zu)\n\n", num_bytes_to_send, MAX_MESSAGE_SIZE);

	// Initial workers
	EchoServer::basic_client client { socket_config, std::span { &generated_message[0], num_bytes_to_send } };
	client.initialize(0, 16);

	auto time_begin = std::chrono::steady_clock::now();
	client.clear_num_completed_requests();

	register_signal_handler();
	while (keep_running)
	{
		::printf("%zu Long Requests, %zu Short Requests\n", client.get_num_long_requests(), client.get_num_short_requests());

		constexpr int status_freq_ms = 2000;
		int timeout_ms = status_freq_ms;

		for (int i = 0; i < 15 && keep_running;)
		{
			client.run_iteration(timeout_ms);

			auto time_end = std::chrono::steady_clock::now();
			auto time_diff = std::chrono::duration_cast<std::chrono::duration<int, std::milli>>(time_end - time_begin).count();
			timeout_ms -= time_diff;

			if (time_diff >= status_freq_ms)
			{
				auto number_of_runs = client.exchange_num_completed_requests(0);
				double rps = (number_of_runs * static_cast<double>(1000)) / static_cast<double>(time_diff);
				::printf("RPS: %f\n", rps);

				time_begin = time_end;
				timeout_ms = status_freq_ms;
				i++;
			}
		}

		//client.add_short_request();
	}

	return 0;
}
