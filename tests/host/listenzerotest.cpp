// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of listen(fd, 0): XNU makes that the longest queue, so several connections may wait
// for an accept.
//   scripts/test-host.sh
#include <sys/un.h>

#include "syscalls.h"

// The numbers below are from XNU's sys/un.h (AF_UNIX, 106 bytes of address) and sys/fcntl.h.
int main() {
  start("listenbacklog");
  const uint64_t mem = guest_pages(16384);
  uint8_t* address = reinterpret_cast<uint8_t*>(mem);
  // Android can deny its shell sockets with a path. Asked of the host, so that a bind the
  // kernel gets wrong still fails.
  sockaddr_un un{};
  un.sun_family = AF_UNIX;
  snprintf(un.sun_path, sizeof un.sun_path, "%s/probe", path::root());
  const int probe = socket(AF_UNIX, SOCK_STREAM, 0);
  if (bind(probe, reinterpret_cast<sockaddr*>(&un), sizeof un) != 0 && (errno == EACCES || errno == EPERM)) {
    puts("skip: no sockets with a path here");
    return finish();
  }
  close(probe);
  for (int backlog : {0, -1, 5}) {
    memset(address, 0, 106);
    address[0] = 106, address[1] = 1;
    snprintf(reinterpret_cast<char*>(address + 2), 20, "/socket%d", backlog);
    const long long l = result(call(B_socket, 1, SOCK_STREAM, 0));
    expect("bind", result(call(B_bind, l, mem, 106)), 0);
    expect("listen", result(call(B_listen, l, static_cast<uint64_t>(static_cast<int64_t>(backlog)))), 0);
    for (int i = 0; i < 5; ++i) {
      const long long c = result(call(B_socket, 1, SOCK_STREAM, 0));
      call(B_fcntl, c, 4 /*F_SETFL*/, 4 /*O_NONBLOCK*/);
      expect("connect", result(call(B_connect, c, mem, 106)), 0);
    }
  }
  return finish();
}
