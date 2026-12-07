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

### k6
k6 is an open-source performance testing tool that can script virtual usage of a network application. Two scripts are provided, `k6/smoke-test.js` and `k6/stress-test.js` to more quickly test actual usage of the `echo-server` binary. They can be run with a command like:
```
$ TCP_PORT=8080 TCP_HOST=localhost k6 run k6/smoke-test.js

         /\      Grafana   /‾‾/
    /\  /  \     |\  __   /  /
   /  \/    \    | |/ /  /   ‾‾\
  /          \   |   (  |  (‾)  |
 / __________ \  |_|\_\  \_____/


     execution: local
        script: k6/smoke-test.js
        output: -

     scenarios: (100.00%) 1 scenario, 3 max VUs, 1m0s max duration (incl. graceful stop):
              * default: 3 looping VUs for 30s (gracefulStop: 30s)



  █ TOTAL RESULTS

    checks_total.......: 198661  3310.9794/s
    checks_succeeded...: 100.00% 198661 out of 198661
    checks_failed......: 0.00%   0 out of 198661

    ✓ Verify data length

    CUSTOM
    tcp_reads...............: 198662 3310.996067/s
    tcp_socket_connecting...: avg=169.7µs  min=0s       med=0s       max=1.03s p(90)=0s       p(95)=0s
    tcp_socket_duration.....: avg=1.06µs   min=0s       med=0s       max=207ms p(90)=0s       p(95)=0s
    tcp_socket_resolving....: avg=0s       min=0s       med=0s       max=0s    p(90)=0s       p(95)=0s
    tcp_sockets.............: 198663 3311.012733/s
    tcp_writes..............: 198663 3311.012733/s

    EXECUTION
    iteration_duration......: avg=318.53µs min=103.97µs med=142.91µs max=1.03s p(90)=167.69µs p(95)=178.44µs
    iterations..............: 198662 3310.996067/s
    vus.....................: 1      min=1         max=3
    vus_max.................: 3      min=3         max=3

    NETWORK
    data_received...........: 56 MB  930 kB/s
    data_sent...............: 56 MB  930 kB/s




running (1m00.0s), 0/3 VUs, 198662 complete and 1 interrupted iterations
default ✓ [======================================] 3 VUs  30s

```
