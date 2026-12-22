// SPDX-License-Identifier: GPL-3.0-or-later

#include "status.h"

#include <cstring>

#include "shm.h"

namespace idroid::status {
namespace {

struct State {
  shm::Lock lock;
  bool known;
  Report current;
};

State* g;

}  // namespace

void init() {
  if (!g) g = shm::make<State>();
}

void before_fork() {}

void after_fork(bool) {}

void report(const Report& r) {
  if (!g) return;
  shm::Hold h(g->lock);
  g->current = r;
  g->known = true;
}

bool current(Report* out) {
  if (!g || !out) return false;
  shm::Hold h(g->lock);
  if (!g->known) {
    memset(out, 0, sizeof(*out));
    return false;
  }
  *out = g->current;
  return true;
}

}  // namespace idroid::status
