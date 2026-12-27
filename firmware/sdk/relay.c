// v35 0x0801dbec, tables at 0x0801ddc0. Bits 0 and 1 are PA6 and PA7.
#include "application.h"
static const uint8_t heating[] = {2, 5, 0, 2, 2, 2, 0, 0};
static const uint8_t cooling[] = {2, 5, 5, 1, 1, 1, 0, 0};
static const uint8_t boost[] = {0, 0, 0, 0, 0, 1, 0, 0};
static const uint8_t options[] = {0, 7, 5, 5, 7, 13, 0, 0};

// v35 equipment.c and period_finish.c. The physical model determines
// available operations and whether a shared route has been reserved.
void neo_route(Snapshot *state) {
  Settings *s = &state->settings;
  uint8_t *cfg = (uint8_t *)s, *run = (uint8_t *)&state->runtime;
  unsigned model = cfg[119];
  if (model >= 6) return;
  unsigned a = heating[model], b = cooling[model], m = options[model];
  unsigned shared = (state->runtime.flags & 0x1100) == 0x1100;
  unsigned route = s->flags & 0x40400;
  unsigned modes = 0, preferred = 0;
  if (b && !(shared && (a == b || boost[model] == b) && route == 0x40000)) {
    modes |= 4;
    preferred = 2;
  }
  if (a && !(shared && a == b && route == 0x40400)) {
    modes |= 2;
    preferred = 1;
    if (b && a != b && model != 5) modes |= 1;
  }
  if (m & 1) {
    modes |= 8;
    preferred = 0;
  }
  run[7] = modes;
  unsigned op = cfg[7];
  static const uint8_t required[] = {8, 2, 4, 1};
  if (op > 3 || !(modes & required[op])) {
    op = cfg[7] = preferred;
    dirty |= 0x10;
  }
  unsigned active = op == 1 ? m & 10 : op == 2 ? m & 4 : m & 14;
  unsigned flags = op ? (active ? 6 : 1) : ((s->flags & 0x4000) ? 2 : 3);
  run[8] = flags;
  unsigned old = s->flags, option = cfg[95];
  if (s->flags & 0x8000) {
    if (!(flags & 4)) {
      s->flags &= ~0x8000u;
      cfg[95] = !(flags & 1);
    }
  } else if (!option && !(flags & 1)) {
    if (flags & 4) s->flags |= 0x8000;
    else cfg[95] = 1;
  } else if (option && !(flags & 2)) {
    cfg[95] = 0;
  }
  if (old != s->flags || option != cfg[95]) dirty |= 0x10;
}

unsigned relay_mask(unsigned flags, unsigned equipment) {
  if (equipment >= 8)
    return 0;
  unsigned a = heating[equipment], b = cooling[equipment], c = boost[equipment];
  unsigned mask = 0;
  if (flags & 8) {
    if (flags & 3)
      mask = a | ((flags & 0x10000) ? c : 0);
    else if (flags & 4)
      mask = b;
    else if (flags & 16)
      mask = 2;
  }
  if (a == 5 || b == 5 || c == 5)
    mask = (mask & 1) ? 1 : 2;
  if (a == 6 || b == 6 || c == 6)
    mask = (mask & 2) ? 2 : 1;
  return mask & 3;
}
