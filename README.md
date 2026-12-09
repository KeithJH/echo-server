# echo-server
[![Build and Test](https://github.com/KeithJH/echo-server/actions/workflows/cmake-single-platform.yml/badge.svg)](https://github.com/KeithJH/echo-server/actions/workflows/cmake-single-platform.yml)
## Goal
Explore and demonstrate creating a simple "echo server" with sockets and
edge-triggered polling. Connecting to the server over unix sockets or IPv4
sends back any content written to the server. The server can handle multiple
clients with work distributed over a number of worker threads, though the
number of clients can be larger than the number of worker threads.

## Dependencies
Requires the io_uring library [`liburing`](https://github.com/axboe/liburing).

Building also requires `cmake`, a supported build system (like `make` or `ninja`), and a c++ compiler (like `g++` or `clang++`).
```
# pacman -S cmake make gcc liburing
# dnf install cmake make g++ liburing-devel
# apt install cmake make g++ liburing-dev
```

## Building
Built using CMake, with optional presets for `debug` and `release`. Only tested
on Linux with `g++` and `clang++`.
```
$ cmake --list-presets
Available configure presets:

  "debug"   - debug
  "release" - release
```

Building with a preset configuration:
```
$ cmake --preset debug
$ cmake --build build/debug/
```

Building with a manual configuration:
```
$ mkdir mybuild
$ cmake -S. -Bmybuild -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
$ cmake --build mybuild
```

## Running
The created `echo-server` binary expects two arguments. The first is either
"inet" or "unix", followed by either a port number or file path, respectively.

To start a server and connect over standard IPv4 TCP:
```
$ ./build/debug/src/EchoServerCli/echo-server inet 9090 &
$ nc -Nv localhost 9090
Connection to localhost (127.0.0.1) 9090 port [tcp/*] succeeded!
<type some message>
<same message is replied back>
EOF from client connection
```

To start a server and connect over Unix sockets:
```
$ ./build/debug/src/EchoServerCli/echo-server unix file.sock
$ nc -NU file.sock
<type some message>
<same message is replied back>
EOF from client connection
```

## Testing
### CTest
A minimal test harness is hooked up through `ctest` and can be run with a command like:
```
$ ctest --test-dir ./build/debug/
Internal ctest changing into directory: ~/source/repos/echo-server/build/release
Test project ~/source/repos/echo-server/build/release
    Start 1: SimpleTests
1/1 Test #1: SimpleTests ......................   Passed    0.00 sec
```

This will simply test that sockets can be initialized in both "inet" and "unix" modes.

### Custom client
A custom client is also implemented with similar parameters to the server, as
you are able to specify either "inet" or "unix" modes. An optional third
parameter controls the size of buffers used for sending and receiving. This
does some validation on the payload, but the used pattern is simple enough
that out-of-order messages may not be caught.
```
$ ./echo-client
Usage: echo-client <socket_type> <argument> [send_message_size]

echo-client inet <port>
echo-client unix <path>

$ ./build/debug/src/EchoClient/echo-client inet 9090
Connecting with 'inet' on port 8080
Message size set to 1024 (Max: 16384)

16 Long Requests, 0 Short Requests
RPS: 202760.500000
RPS: 202792.500000
RPS: 203038.500000
```

### `pv` and `nc`
A helpful quick test for throughput:
```
$ pv /dev/zero | nc -N localhost 9090 > /dev/null
2.00GiB 0:00:02 [1.00GiB/s] [       <=>
```

### Test against `/dev/random`
A quick correctness test:
```
$ pushd /dev/shm
$ dd if=/dev/random of=random bs=1M count=1024
$ nc -N localhost 8000 < random > test
$ diff random test
```

### k6

NOTE: attempts at these scripts are essentially abandoned for the moment and don't work as expected.

k6 is an open-source performance testing tool that can script virtual usage of a network application. Two scripts are provided, `k6/smoke-test.js` and `k6/stress-test.js` to more quickly test actual usage of the `echo-server` binary. They can be run with a command like:
```
$ TCP_PORT=8080 TCP_HOST=localhost k6 run k6/smoke-test.js
```
