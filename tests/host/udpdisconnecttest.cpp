// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of a connected UDP socket's association being dissolved, by connect to AF_UNSPEC or
// to a null address (which answer an error all the same, connect(2)) and by disconnectx(2):
// there is no peer after it, the socket has the port it had, and it takes a datagram from
// anyone. disconnectx of a TCP connection shuts it down.
//   scripts/test-host.sh
#include <netinet/in.h>
#include <poll.h>
#include <sys/wait.h>

#include <atomic>
#include <thread>

#include "syscalls.h"

namespace {

// A Darwin IPv4 address, at `at` in guest memory.
void ipv4(uint64_t at, int port, uint8_t last = 1) {
  uint8_t* p = reinterpret_cast<uint8_t*>(at);
  memset(p, 0, 16);
  p[0] = 16, p[1] = 2, p[2] = port >> 8, p[3] = port, p[4] = 127, p[7] = last;
}

int host_port(int fd) {
  sockaddr_in in{};
  socklen_t n = sizeof in;
  return getsockname(fd, reinterpret_cast<sockaddr*>(&in), &n) == 0 ? ntohs(in.sin_port) : -1;
}

int udp_socket() { return static_cast<int>(result(call(B_socket, 2, SOCK_DGRAM, 0))); }

// The port a socket gets back: bound to an address without a port, and with another socket at
// the same port meanwhile, at another address and at its own.
void ports(uint64_t mem) {
  const int server = udp_socket();
  ipv4(mem, 0);
  expect("bind the server", result(call(B_bind, server, mem, 16)), 0);
  const int to = host_port(server);
  for (int how = 0; how < 3; ++how) {
    const int fd = udp_socket(), other = udp_socket();
    int on = 1, off = 0;
    if (how == 2)
      for (int s : {fd, other}) setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    ipv4(mem, 0);
    if (!how) expect("bind to an address", result(call(B_bind, fd, mem, 16)), 0);
    ipv4(mem, to);
    expect("connect", result(call(B_connect, fd, mem, 16)), 0);
    const int port = host_port(fd);
    ipv4(mem, port, how == 1 ? 2 : 1);
    if (how) expect("bind the other", result(call(B_bind, other, mem, 16)), 0);
    if (how == 2) setsockopt(other, SOL_SOCKET, SO_REUSEADDR, &off, sizeof off);
    // The port is not to be had in the last case, and disconnectx says so.
    expect("disconnectx", result(call(B_disconnectx, fd, 0, 0)), how == 2 ? -48 /*EADDRINUSE*/ : 0);
    expect("the port", host_port(fd), how == 2 ? 0 : port);
    close(fd);
    close(other);
  }
  close(server);
}

// A connect to nowhere while another thread puts a TCP connection in the descriptor's place:
// that one stays connected.
void replaced(uint64_t mem) {
  const int l = socket(AF_INET, SOCK_STREAM, 0), tcp = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in in{};
  in.sin_family = AF_INET;
  in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t n = sizeof in;
  expect("a TCP connection", bind(l, reinterpret_cast<sockaddr*>(&in), n) || listen(l, 1) ||
                                 getsockname(l, reinterpret_cast<sockaddr*>(&in), &n) ||
                                 connect(tcp, reinterpret_cast<sockaddr*>(&in), n), 0);
  const int udp = udp_socket(), fd = dup(udp);
  ipv4(mem, 9999);
  ipv4(mem + 64, 0);
  memset(reinterpret_cast<void*>(mem + 66), 0, 14);
  std::atomic<bool> stop{false};
  std::thread swap([&] {
    while (!stop) {
      call(B_dup2, tcp, fd);
      call(B_dup2, udp, fd);
    }
  });
  int lost = 0;
  for (int i = 0; i < 3000 && !lost; ++i) {
    call(B_connect, udp, mem, 16);
    call(B_connect, fd, mem + 64, 16);
    lost = getpeername(tcp, reinterpret_cast<sockaddr*>(&in), &(n = sizeof in)) != 0;
  }
  stop = true;
  swap.join();
  expect("the connection in its place is lost", lost, 0);
  for (int s : {l, tcp, udp, fd}) close(s);
}

// A private loopback port's socket, held by a child too: what one of them dissolves, the
// other's send does not connect again.
void shared(uint64_t mem) {
  const int server = udp_socket(), fd = udp_socket();
  ipv4(mem, 53);
  // Its name is a socket with a path, which Android can deny its shell.
  if (const long long e = result(call(B_bind, server, mem, 16)); e == -13 /*EACCES*/ || e == -1 /*EPERM*/) {
    puts("skip: no private port here");
    close(server);
    close(fd);
    return;
  } else {
    expect("bind to a private port", e, 0);
  }
  expect("connect to the private port", result(call(B_connect, fd, mem, 16)), 0);
  int go[2];
  expect("pipe", pipe(go), 0);
  const pid_t child = fork();
  if (!child) {
    char c;
    (void)!read(go[0], &c, 1);
    strcpy(reinterpret_cast<char*>(mem + 64), "x");
    _exit(result(call(B_sendto, fd, mem + 64, 1, 0, 0, 0)) == 1);
  }
  expect("disconnectx", result(call(B_disconnectx, fd, 0, 0)), 0);
  expect("tell the child", write(go[1], "x", 1), 1);
  int status = -1;
  waitpid(child, &status, 0);
  expect("the child's send", status, 0);
  for (int s : {server, fd, go[0], go[1]}) close(s);
}

}  // namespace

int main() {
  // From XNU's sys/socket.h, sys/errno.h and (the F_SETFL below) sys/fcntl.h.
  enum { darwin_inet6 = 30, eaddrnotavail = 49, eafnosupport = 47, enotconn = 57, eopnotsupp = 102, einval = 22 };
  start("disconnect");
  const uint64_t mem = guest_pages(16384);
  uint8_t* m = reinterpret_cast<uint8_t*>(mem);
  const uint64_t server = mem, self = mem + 64, other = mem + 128, none = mem + 192, len = mem + 256, data = mem + 320;
  for (bool v6 : {false, true}) {
    const uint32_t size = v6 ? 28 : 16;
    auto loopback = [&](uint64_t at) {
      memset(reinterpret_cast<void*>(at), 0, 32);
      uint8_t* p = reinterpret_cast<uint8_t*>(at);
      p[0] = size, p[1] = v6 ? darwin_inet6 : 2;
      if (v6) p[23] = 1;
      else p[4] = 127, p[7] = 1;
    };
    auto name = [&](int fd, uint64_t at, int which = B_getsockname) {
      memcpy(reinterpret_cast<void*>(len), &size, sizeof size);
      return result(call(which, fd, at, len));
    };
    auto udp = [&] {
      const long long fd = result(call(B_socket, v6 ? darwin_inet6 : 2, SOCK_DGRAM, 0));
      if (fd < 0) return -1;
      call(B_fcntl, fd, 4 /*F_SETFL*/, 4 /*O_NONBLOCK*/);
      return static_cast<int>(fd);
    };
    const int a = udp(), b = udp();
    if (a < 0 || b < 0) {
      if (!v6) expect("socket", a, 0);
      continue;  // a host without IPv6
    }
    loopback(server);
    if (result(call(B_bind, b, server, size))) {
      if (!v6) expect("bind", -1, 0);
      continue;
    }
    name(b, server);
    for (int how = 0; how < 3; ++how) {
      const int fd = udp();
      expect("connect", result(call(B_connect, fd, server, size)), 0);
      name(fd, self);
      uint8_t port[2];
      memcpy(port, m + 66, 2);
      memset(m + 192, 0, 32);
      m[192] = size, m[193] = how ? (v6 ? darwin_inet6 : 2) : 0;
      if (how == 2) expect("disconnectx", result(call(B_disconnectx, fd, 0, 0)), 0);
      else expect("connect to nowhere", result(call(B_connect, fd, none, size)), how ? -eaddrnotavail : -eafnosupport);
      expect("its peer", name(fd, other, B_getpeername), -enotconn);
      name(fd, self);
      expect("its port", memcmp(port, m + 66, 2), 0);
      expect("disconnectx again", result(call(B_disconnectx, fd, 0, 0)), -enotconn);
      // From a socket that was not its peer.
      loopback(other);
      memcpy(m + 130, port, 2);
      memcpy(m + 320, "hello", 5);
      expect("send to it", result(call(B_sendto, a, data, 5, 0, other, size)), 5);
      expect("what it receives", result(call(B_read, fd, data, 100)), 5);
      expect("connect again", result(call(B_connect, fd, server, size)), 0);
      expect("an association it has not", result(call(B_disconnectx, fd, 7, 0)), -einval);
      close(fd);
    }
    close(a);
    close(b);
  }
  // TCP: both ends see the end.
  memset(m, 0, 64);
  m[0] = 16, m[1] = 2, m[4] = 127, m[7] = 1;
  const int l = static_cast<int>(result(call(B_socket, 2, SOCK_STREAM, 0)));
  expect("bind TCP", result(call(B_bind, l, server, 16)), 0);
  expect("listen", result(call(B_listen, l, 1)), 0);
  const uint32_t size = 16;
  memcpy(m + 256, &size, sizeof size);
  call(B_getsockname, l, server, len);
  const int c = static_cast<int>(result(call(B_socket, 2, SOCK_STREAM, 0)));
  expect("connect TCP", result(call(B_connect, c, server, 16)), 0);
  const int s = static_cast<int>(result(call(B_accept, l, 0, 0)));
  expect("disconnectx TCP", result(call(B_disconnectx, c, 0, 0)), 0);
  call(B_fcntl, s, 4 /*F_SETFL*/, 4 /*O_NONBLOCK*/);
  pollfd end{s, POLLIN, 0};
  poll(&end, 1, 2000);
  expect("the other end reads", result(call(B_read, s, data, 10)), 0);
  const int u = static_cast<int>(result(call(B_socket, 1, SOCK_STREAM, 0)));
  expect("disconnectx of a local socket", result(call(B_disconnectx, u, 0, 0)), -eopnotsupp);
  ports(mem);
  replaced(mem);
  shared(mem);
  return finish();
}
