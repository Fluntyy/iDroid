// SPDX-License-Identifier: GPL-3.0-or-later

// Synthetic route records; exercise the real production NET_RT_DUMP serializer.
#include <arpa/inet.h>
#include <initializer_list>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>
#include "../../kernel/network_route.h"
#include "../../kernel/wifi.h"
#include "../../kernel/proc.h"
#include "../../kernel/trap.h"
namespace idroid::wifi {
CarPlayLink active;
bool g_enabled = false;
bool g_associated = false;
bool g_control_plane = false;
CarPlayLink carplay_link() { return active; }
bool enabled() { return g_enabled; }
bool powered() { return false; }
bool associated() { return g_associated; }
bool control_plane() { return g_control_plane; }
}
namespace idroid::proc { int32_t self_pid() { return 1; } Transfers& transfers() { static Transfers value{}; return value; } }
namespace idroid::path { const char* root() { return "/"; } size_t root_len() { return 1; } }
namespace idroid::trap {
static NetworkRoute fixture;
NetworkRoute network_route() { return fixture; }
uint32_t net_guest_ifindex_to_host(uint32_t) { return 0; }
uint32_t net_host_ifindex_to_guest(uint32_t) { return 0; }
bool net_loopback(const sockaddr_storage&) { return false; }
bool copy_in(void* dst, uint64_t src, size_t n) { memcpy(dst, reinterpret_cast<void*>(src), n); return true; }
bool copy_out(uint64_t dst, const void* src, size_t n) { memcpy(reinterpret_cast<void*>(dst), src, n); return true; }
Sys net_mib(const int*, unsigned, uint64_t, uint64_t);
bool net_ioctl(int, uint32_t, uint64_t, Sys*);
}
int main() {
  using namespace idroid::trap;
  fixture.addr = 1; fixture.mask = 0xffffff; fixture.published = true; fixture.flags = 0x0864;
  const int name[] = {4,17,0,2,1,0};
  unsigned char bytes[512] = {};
  auto dump = [&] {
    uint64_t size = sizeof bytes;
    auto result = net_mib(name, 6, reinterpret_cast<uint64_t>(bytes), reinterpret_cast<uint64_t>(&size));
    return result.err ? UINT64_MAX : size;
  };
  if (!fixture.routed() || dump() != 0) {
    fprintf(stderr, "NET_RT_DUMP published nondefault omitted: FAILED\n"); return 1;
  }
  fixture.flags |= 1;
  if (!fixture.routed() || dump() != 144 || bytes[2] != 5 || bytes[3] != 4) return 2;
  fixture.addr = 0;
  if (fixture.routed() || dump() != 0) return 3;
  // CarPlay is an extra local address for the sender. Both copies of
  // getifaddrs see it, but NET_RT_DUMP and the default address stay intact.
  using idroid::wifi::active;
  active = {htonl(0xc0a80132), htonl(0xffffff00), htonl(0xc0a80116), 1};
  if (dump() != 0) return 4;
  fixture.addr = htonl(0x0a000002);
  if (dump() != 144) return 5;
  uint32_t addr, mask;
  if (!net_en0_ipv4(&addr, &mask) || addr != fixture.addr || mask != fixture.mask) return 6;
  for (int op : {3, 6}) {
    int list[] = {4, 17, 0, 2, op, 4};
    size_t first = (op == 3 ? 112 : 160) + 24;
    auto addresses = [&] {
      uint64_t size = sizeof bytes;
      auto r = net_mib(list, 6, reinterpret_cast<uint64_t>(bytes), reinterpret_cast<uint64_t>(&size));
      return r.err ? UINT64_MAX : size;
    };
    if (addresses() != first + 2 * 68 || memcmp(bytes + first + 40, &active.local, 4) ||
        memcmp(bytes + first + 24, &active.mask, 4) || memcmp(bytes + first + 108, &fixture.addr, 4)) return 7;
    uint32_t old = fixture.addr;
    fixture.addr = active.local;
    if (addresses() != first + 68) return 8;
    fixture.addr = old;
    active.mdns_responder = true;
    if (addresses() != first + 68 || memcmp(bytes + first + 40, &active.local, 4)) return 9;
    active.mdns_responder = false;
  }
  active = {};
  // SIOCGIFMEDIA: do not report IFM_IEEE80211 on cellular when CarPlay and Wi-Fi are idle.
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return 10;
  auto media_of = [&] {
    unsigned char req[48] = {};
    memcpy(req, "en0", 3);
    int32_t count = 0;
    uint64_t list = 0;
    memcpy(req + 32, &count, sizeof count);
    memcpy(req + 36, &list, sizeof list);
    Sys out{};
    if (!net_ioctl(fd, 0xc02c6938u, reinterpret_cast<uint64_t>(req), &out) || out.err) return -1;
    int32_t res[5] = {};
    memcpy(res, req + 16, sizeof res);
    return res[0];
  };
  fixture.addr = htonl(0x0a000002);
  fixture.flags = 0x086d;  // cellular (functional_type() == 5)
  idroid::wifi::g_enabled = true;
  idroid::wifi::g_control_plane = true;
  idroid::wifi::g_associated = false;
  active = {};
  if (media_of() != 0x20) { close(fd); return 11; }
  idroid::wifi::g_associated = true;
  if (media_of() != 0x80) { close(fd); return 12; }
  idroid::wifi::g_associated = false;
  active = {htonl(0xc0a80132), htonl(0xffffff00), htonl(0xc0a80116), 1};
  if (media_of() != 0x80) { close(fd); return 13; }
  active = {};
  fixture.flags = 0x0807;  // Wi-Fi (functional_type() == 3)
  idroid::wifi::g_control_plane = false;
  if (media_of() != 0x80) { close(fd); return 14; }
  idroid::wifi::g_enabled = false;
  idroid::wifi::g_associated = false;
  idroid::wifi::g_control_plane = false;
  active = {};
  close(fd);
  puts("route interface replay: default and scoped addresses ok");
}
