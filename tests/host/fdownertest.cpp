// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of FIOASYNC, F_SETOWN and F_GETOWN (and their ioctls) on a socket: what nginx asks
// of the channel to each worker before it forks one, and gives the worker up if refused.
//   scripts/test-host.sh
#include "syscalls.h"

int main() {
  // From XNU's sys/filio.h and sys/fcntl.h.
  enum : uint64_t { fioasync = 0x8004667d, fiosetown = 0x8004667c, fiogetown = 0x4004667b };
  enum { f_getown = 5, f_setown = 6 };
  start("fdowner");
  const uint64_t mem = guest_pages(16384);
  int* m = reinterpret_cast<int*>(mem);
  expect("socketpair", result(call(B_socketpair, 1, SOCK_STREAM, 0, mem)), 0);
  const int fd = m[0];
  const long long self = result(call(B_getpid));
  m[4] = 1;
  expect("FIOASYNC on", result(call(B_ioctl, fd, fioasync, mem + 16)), 0);
  expect("no owner", result(call(B_fcntl, fd, f_getown)), 0);
  expect("F_SETOWN", result(call(B_fcntl, fd, f_setown, self)), 0);
  expect("F_GETOWN", result(call(B_fcntl, fd, f_getown)), self);
  const long long alias = result(call(B_dup, fd));
  expect("F_GETOWN of a duplicate", result(call(B_fcntl, alias, f_getown)), self);
  // Data that arrives must not end the process.
  expect("write", write(m[1], "x", 1), 1);
  usleep(50000);
  m[4] = 0;
  expect("FIOSETOWN nobody", result(call(B_ioctl, fd, fiosetown, mem + 16)), 0);
  m[4] = 7;
  expect("FIOGETOWN", result(call(B_ioctl, fd, fiogetown, mem + 16)), 0);
  expect("its owner", m[4], 0);
  m[4] = 0;
  expect("FIOASYNC off", result(call(B_ioctl, fd, fioasync, mem + 16)), 0);
  expect("F_SETOWN of a closed descriptor", result(call(B_fcntl, 700, f_setown, self)), -9);
  expect("FIOASYNC of a closed descriptor", result(call(B_ioctl, 700, fioasync, mem + 16)), -9);
  // XNU looks for no process; a number that is no process's is accepted.
  expect("F_SETOWN of no process", result(call(B_fcntl, fd, f_setown, 99999)), 0);
  expect("F_SETOWN of the lowest number", result(call(B_fcntl, fd, f_setown, static_cast<uint64_t>(INT64_C(-2147483648)))), 0);

  // A datagram socket that connects to a private loopback port is another one on the host.
  const long long udp = result(call(B_socket, 2, SOCK_DGRAM, 0));
  expect("F_SETOWN of a UDP socket", result(call(B_fcntl, udp, f_setown, self)), 0);
  uint8_t* address = reinterpret_cast<uint8_t*>(mem + 64);
  address[0] = 16, address[1] = 2, address[3] = 53, address[4] = 127, address[7] = 1;
  call(B_connect, udp, mem + 64, 16);
  expect("its owner after a connect", result(call(B_fcntl, udp, f_getown)), self);
  return finish();
}
