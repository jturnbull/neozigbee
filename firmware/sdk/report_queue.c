// 0x08020808, 0x080207f8, 0x08020828 and the report construction in
// 0x0802073e. The caller supplies the tick and captures the frame before TX.
#include PLATFORM_HEADER
#include "stack/include/ember.h"

#include "programme.h"

Report reports[] = {{0x101}, {0x102}, {0x103}, {0x104}, {0x105}, {0x106},
                    {0x107}, {0x108}, {0x109}, {0x10a}, {0x110}};

void mark_report(uint16_t block) {
  for (unsigned i = 0; i < COUNTOF(reports); i++)
    if (reports[i].block == block) {
      reports[i].pending = 1;
      return;
    }
}

static void clear(Report *r) {
  r->pending = 0;
  r->delay = 15;
}

void report_read(uint16_t block) {
  for (unsigned i = 0; i < COUNTOF(reports); i++)
    if (reports[i].block == block)
      clear(&reports[i]);
}

unsigned capture_report(uint16_t block);

unsigned report_tick(void) {
  Report *next = NULL;
  for (unsigned i = 0; i < COUNTOF(reports); i++) {
    Report *r = &reports[i];
    if (r->delay)
      r->delay--;
    if (!next && r->pending && !r->delay)
      next = r;
  }
  if (!next)
    return 0;
  if (emberNetworkState() != EMBER_JOINED_NETWORK)
    return 0;
  clear(next);
  if (next->block == 0x110)
    return 0;
  if (capture_report(next->block))
    return 1;
  next->pending = 1;
  return 0;
}
