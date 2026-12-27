#include "defaults.h"

_Static_assert(sizeof(Settings) == 0x1a4, "v35 model span");

// Little-endian words in fields the schedule model leaves unnamed.
static void word(Settings *s, unsigned offset, uint16_t value) {
  uint8_t *bytes = (uint8_t *)s;
  bytes[offset] = value;
  bytes[offset + 1] = value >> 8;
}

// v35 0x0801b124 with mode 1. The original clears 0x1dc bytes and sets
// peak_day to wall / 86400. Our model ends at 0x1a4 and starts at time 0.
void neo_defaults(Settings *s) {
  // v35 weekday and weekend rows at 0x0801b284 and 0x0801b29c.
  enum { warm = 3490, cool = 3040 };
  static const Period weekday[6] = {{7, 0, warm},  {9, 0, cool},
                                    {16, 0, warm}, {22, 0, cool},
                                    {24, 0, cool}, {24, 0, cool}};
  static const Period weekend[6] = {{9, 0, warm},  {22, 0, cool},
                                    {24, 0, warm}, {24, 0, cool},
                                    {24, 0, cool}, {24, 0, cool}};
  // Both timer rows (0x0801b274 and 0x0801b2b4) are identical.
  static const Interval timers[4] = {
      {7, 0, 9, 0}, {16, 0, 20, 0}, {24, 0, 24, 0}, {24, 0, 24, 0}};
  *s = (Settings){.flags = 0x8040,
                  .grouping = 1,
                  .reserved = {0, 1, 1},
                  .default_level = 2680,
                  .hold = warm,
                  .override = INT16_MAX,
                  .second_override = INT16_MAX,
                  .hold_override = INT16_MAX,
                  .level = INT16_MAX,
                  .second_level = 3670,
                  .second_hold = 3670,
                  .second_hold_override = INT16_MAX};
  word(s, 0x22, 90);   // Differential
  word(s, 0x24, 4120); // Limit
  word(s, 0x28, 1200); // Preheat estimate
  for (unsigned i = 0x50; i < 0x58; i += 2)
    word(s, i, INT16_MAX);
  word(s, 0x58, UINT16_MAX);
  word(s, 0x78, 180);
  for (unsigned day = 0; day < 7; ++day) {
    const Period *row = day == 0 || day == 6 ? weekend : weekday;
    for (unsigned i = 0; i < 6; ++i)
      s->heating[day][i] = row[i];
    for (unsigned i = 0; i < 4; ++i)
      s->timers[day][i] = timers[i];
  }
}
