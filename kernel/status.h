// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::status {

// Host cellular and Wi-Fi status pushed from Android's StatusLink over status.sock.
// Matches the binary payload after the 4-byte 'IDST' magic in kernel/hostlink.cpp.
struct Report {
  uint8_t sim_present;      // 0 or 1
  uint8_t cell_active;      // 0 or 1 (Android TRANSPORT_CELLULAR validated/connected)
  uint8_t bars;             // 0..4 cellular signal bars
  uint8_t data_net_type;    // 0=None, 1=GPRS, 2=EDGE, 3=3G, 4=4G, 5=LTE, 6=5G, 7=5G+
  uint8_t wifi_active;      // 0 or 1 (Android TRANSPORT_WIFI connected)
  uint8_t wifi_bars;        // 0..3 Wi-Fi signal bars
  uint8_t carrier_len;      // 0..63 bytes of UTF-8 carrier name
  uint8_t reserved;
  char carrier[64];
  uint32_t cell_ipv4;       // network byte order, 0 if no cellular IPv4
  uint32_t cell_mask;       // network byte order, 0 -> default 255.255.255.0
  uint32_t cell_gateway;    // network byte order, 0 -> derive from cell_ipv4/mask
};
static_assert(sizeof(Report) == 84, "unexpected status report size");

void init();
void before_fork();
void after_fork(bool child);
void report(const Report& r);
bool current(Report* out);

}  // namespace idroid::status
