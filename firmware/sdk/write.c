// 0x080252ca, 0x080253dc. The stock gather advances the destination
// only when a byte is included, even for a window starting mid-row.
#include "application.h"
#include "peripherals.h"
uint8_t neo_leave_requested;

uint8_t schedule_write(Settings *s, unsigned block, unsigned offset,
                       unsigned length, const uint8_t *data) {
  if (block < 0x102 || block > 0x109)
    return 0x86;
  unsigned pair = (block - 0x102) % 4;
  unsigned days = pair == 3 ? 1 : 2;
  int timer = block >= 0x106;
  unsigned size = timer ? days * 16 : days * 24 + 1;
  if (offset > size || length > size - offset)
    return 0x89;
  ChangeState changes = {timer ? (uint8_t *)s->timers : (uint8_t *)s->heating,
                         &dirty, reports};
  for (unsigned i = 0; i < days; i++) {
    unsigned day = pair * 2 + i;
    if (timer) {
      uint8_t row[16];
      for (unsigned j = 0; j < 16; j++) {
        unsigned pos = i * 16 + j;
        row[j] = pos >= offset && pos < offset + length
                     ? data[pos - offset]
                     : changes.week[16 * day + j];
      }
      update_row(&changes, day, row, 1);
    } else {
      uint8_t wire[18];
      Period row[6];
      encode_programme(s->heating, day, s->flags, wire);
      unsigned n = 0;
      for (unsigned j = 0; j < 18; j++) {
        unsigned pos =
            j < 12 ? 12 * i + j : (day == 6 ? 19 : 37 + i * 6) + j - 12;
        if (pos >= offset && pos < offset + length)
          wire[n++] = data[pos - offset];
      }
      decode_programme(wire, s->flags, row);
      update_row(&changes, day, (const uint8_t *)row, 0);
    }
  }
  return 0;
}

#include "temperature_units.h"
#include "tempmath.h"
int neo_report(unsigned, uint8_t *, Snapshot *);

static void set_byte(uint8_t *p, uint8_t v, unsigned change) {
  if (*p != v) {
    *p = v;
    dirty |= change;
  }
}

static void set_word(uint8_t *p, uint16_t v, unsigned change) {
  set_byte(p, v, change);
  set_byte(p + 1, v >> 8, change);
}

static void secondary(Settings *s, int t) {
  if (s->second_level != t) {
    s->flags &= ~0x80000u;
    s->second_level = t;
    dirty |= 0x10;
  }
}

// 0x080247c0. Thermostat configuration bytes in the 0x10a report.
static int configuration(Settings *s, unsigned offset, uint8_t v) {
  uint8_t *cfg = (uint8_t *)s;
  unsigned unit = !!(s->flags & 32);
  Context ctx = {0};
  switch (offset) {
  case 3:
  case 6:
  case 10: {
    unsigned field = offset == 3 ? 34 : offset == 6 ? 36 : 38;
    int result = field_value(field, unpack_half(v, unit, 1), unit, 0, 0, &ctx);
    set_word(cfg + (offset == 3   ? 34
                    : offset == 6 ? 32
                                  : 120),
             result, offset == 6 ? 0x90 : 0x10);
    break;
  }
  case 4:
    set_word(cfg + 16, unpack_half(v, unit, 0), 0x10);
    set_word(cfg + 30, s->default_level, 0x10);
    break;
  case 5:
    set_byte(cfg + 39, v > 15 ? 15 : v, 0x10);
    break;
  case 7:
    set_word(cfg + 36, unpack_half(v, unit, 0), 0x10);
    break;
  case 8:
    set_byte(cfg + 38, v > 5 ? 5 : v, 0x10);
    break;
  case 9: {
    int t = unpack_half(v, unit, 0);
    secondary(s, t);
    break;
  }
  case 58:
    if (v < 6 && !cfg[119])
      set_byte(cfg + 119, v, 0x10);
    break;
  default:
    return 0;
  }
  return 1;
}

static void flag(uint32_t *p, uint32_t mask, unsigned value, unsigned change) {
  uint32_t next = value ? *p | mask : *p & ~mask;
  if (next != *p) {
    *p = next;
    dirty |= change;
  }
}

int round_display(int, int, int);

static void operation(Settings *s, unsigned value) {
  uint8_t *cfg = (uint8_t *)s;
  if (!value && (s->flags & 0x8000))
    set_byte(cfg + 95, 0, 0x10);
  flag(&s->flags, 0x8000, value, 0x10);
}

static void update_units(Snapshot *state, uint8_t v) {
  Settings *s = &state->settings;
  flag(&s->flags, 2, v & 1, 0x10);
  flag(&s->flags, 4, v & 4, 0x10);
  if ((v & 8) && !(s->flags & 8))
    flag(&s->flags, 1, 0, 0x10);
  flag(&s->flags, 8, v & 8, 0x10);
  neo_set_units(state, !!(v & 16));
}

void neo_set_units(Snapshot *state, int unit) {
  Settings *s = &state->settings;
  Runtime *r = &state->runtime;
  if (unit != !!(s->flags & 32)) {
    flag(&s->flags, 32, unit, 0x90);
    for (unsigned j = 34; j < 42; j += 2)
      set_word((uint8_t *)r + j, MISSING, 0x40);
    r->current = round_display(r->current, unit, 0);
    r->next = round_display(r->next, unit, 0);
  }
}

static void deadline(uint32_t *p, uint32_t value) {
  if (*p != value) {
    *p = value;
    dirty |= 0x10;
  }
}

static unsigned remaining(uint32_t now, uint32_t end, unsigned max) {
  unsigned n = end > now ? (end - now + 59) / 60 : 0;
  return n > max ? max : n;
}

void neo_expire(Settings *s, uint32_t now, uint32_t end) {
  if (end <= now)
    end = 0;
  else if ((end - now + 59) / 60 >= 1052640)
    end = (now / 60 + 1052639) * 60;
  deadline(&s->expires, end);
}

uint32_t calendar_split(uint32_t, uint8_t *, uint8_t *, uint32_t);
// 0x0801c3e6 adjusts holds relative to the new wall clock.
int neo_set_time(Snapshot *st, uint32_t wall) {
  Settings *s = &st->settings;
  Runtime *r = &st->runtime;
  unsigned hold = st->wall ? remaining(st->wall, s->hold_until, 5999) : 0;
  if (s->hold_until > st->wall && s->hold_until - st->wall > 5999u * 60)
    hold = 0;
  if (!neo_set_clock(wall))
    return 0;
  st->wall = neo_wall;
  if (!hold && s->hold_until)
    flag(&s->flags, 1, 0, 0x10);
  uint8_t t[3], d[4];
  calendar_split(st->wall, t, d, 0);
  r->hour = t[2];
  r->minute = t[1];
  r->second_of_minute = t[0];
  r->day = d[3];
  ((uint8_t *)r)[74] = d[2];
  ((uint8_t *)r)[75] = d[1];
  neo_expire(s, st->wall, s->expires);
  deadline(&s->hold_until, hold ? (st->wall / 60 + hold) * 60 : 0);
  if (s->override_time < r->previous_time || s->override_time >= r->next_time)
    flag(&s->flags, 0x10000, 0, 0x10);
  dirty |= 1;
  return 1;
}

static int week_clock(Snapshot *st, unsigned hour, unsigned minute,
                      unsigned day) {
  Runtime *r = &st->runtime;
  unsigned old =
      ((r->day % 7 * 24 + r->hour) * 60 + r->minute) * 60 + r->second_of_minute;
  unsigned next = ((day % 7 * 24 + hour) * 60 + minute) * 60;
  unsigned back = (old + 604800 - next) % 604800;
  flag(&st->settings.flags, 0x2000, 0, 0x10);
  return neo_set_time(st, back < 302400 && back <= st->wall
                              ? st->wall - back
                              : st->wall + (next + 604800 - old) % 604800);
}

static int adjusted(Snapshot *st, int field, int value, int strict) {
  Settings *s = &st->settings;
  uint8_t *cfg = (uint8_t *)s;
  Context ctx = {cfg[32] | cfg[33] << 8,
                 st->runtime.current,
                 s->default_level,
                 s->hold,
                 st->runtime.second,
                 s->second_hold,
                 cfg[5]};
  return field_value(field, value, !!(s->flags & 32), strict, 0, &ctx);
}

// 0x080235da and 0x08023612. In dual mode keep the minimum separation
// between the primary and secondary setpoints.
static int companion(Snapshot *st, int field, int current, int value) {
  int v = adjusted(st, field, current, 0);
  uint8_t *cfg = (uint8_t *)&st->settings;
  if (cfg[7] == 3 && v != MISSING && value != MISSING) {
    int gap = cfg[120] | cfg[121] << 8;
    if (gap == MISSING) return MISSING;
    if ((field == 9 || field >= 14) && v < value + gap) {
      v = (int16_t)(value + gap);
      if (v > adjusted(st, field, 32766, 0))
        v = MISSING;
    } else if (field < 9 && value < v + gap) {
      v = (int16_t)(value - gap);
      if (v < adjusted(st, field, -32766, 0))
        v = MISSING;
    }
  }
  return v;
}

static void paired(Snapshot *st, int field, int16_t *changed, int16_t *other,
                   int value) {
  if (*changed == value)
    return;
  *changed = value;
  dirty |= 0x10;
  *other = companion(st, field, *other, value);
}

void neo_target(Snapshot *st, int v) {
  Settings *s = &st->settings;
  Runtime *r = &st->runtime;
  if (r->mode >= 2 && r->mode <= 4)
    set_word((uint8_t *)s + 30, v, 0x10);
  if (r->mode == 5) {
    paired(st, 15, &s->hold_override, &s->second_hold_override, v);
    flag(&s->flags, 0x20000, 1, 0x10);
  }
  if (r->mode == 6) {
    set_word((uint8_t *)s + 20, adjusted(st, 3, v, 1), 0x10);
    // A previous period can leave the override flag set. A fresh edit belongs
    // to this period even when the requested value matches the saved one.
    deadline(&s->override_time, st->wall);
    flag(&s->flags, 0x10000, 1, 0x10);
    if (r->preheat == 1 || r->preheat == 3) {
      flag(&r->flags, 1, 0, 0x40);
      r->preheat = 4;
    }
  }
}

void neo_secondary_target(Snapshot *st, int v) {
  Settings *s = &st->settings;
  if (st->runtime.mode == 6)
    secondary(s, v);
  if (st->runtime.mode == 5) {
    paired(st, 7, &s->second_hold_override, &s->hold_override, v);
    flag(&s->flags, 0x100000, 1, 0x10);
  }
}

// 0x08024a8a. The increment at runtime offset 69 occurs before validation.
uint8_t status_write(Snapshot *state, unsigned block, unsigned offset,
                     unsigned length, const uint8_t *data) {
  Settings *s = &state->settings;
  uint8_t *cfg = (uint8_t *)s;
  if (block == 0x101)
    ((uint8_t *)&state->runtime)[69]++;
  unsigned size = block == 0x101 ? 54 : 59;
  if (offset > size || length > size - offset)
    return 0x89;
  for (unsigned i = 0; i < length; i++) {
    unsigned pos = offset + i;
    uint8_t v = data[i];
    if (block == 0x10a) {
      if (pos == 0 || pos == 2) {
        unsigned hour = state->runtime.hour, minute = state->runtime.minute,
                 day = state->runtime.day;
        if (pos == 0) {
          if (v >= 24 || i + 1 >= length || data[i + 1] >= 60)
            return 0x87;
          hour = v;
          minute = data[++i];
          if (i + 1 < length)
            day = data[++i];
          else if (day == 7)
            day = 0;
        } else
          day = v;
        if (day >= 7 || !week_clock(state, hour, minute, day))
          return 0x87;
      } else if (pos == 1)
        return 0x87;
      else if (pos == 50 || pos == 54) {
        if (i + 4 > length)
          return 0x87;
        uint32_t value = (uint32_t)v | ((uint32_t)data[i + 1] << 8) |
                         ((uint32_t)data[i + 2] << 16) |
                         ((uint32_t)data[i + 3] << 24);
        if (pos == 50)
          neo_expire(s, state->wall, value);
        else {
          if (!neo_set_time(state, value))
            return 0x87;
          flag(&s->flags, 0x2000, 1, 0x10);
        }
        i += 3;
      } else if (pos == 23)
        flag(&state->runtime.flags, 0x4000, v & 1, 0x40);
      else
        configuration(s, pos, v);
    } else if (pos == 1) {
      update_units(state, v);
    } else if (pos == 2) {
      flag(&s->flags, 0x100, v & 1, 0x10);
      if ((v & 4) && !(s->flags & 0x400))
        flag(&s->flags, 0x800, 1, 0x10);
      flag(&s->flags, 0x400, v & 4, 0x10);
      if (!(v & 16)) {
        set_word(cfg + 93, 0, 0x10);
        neo_leave_requested = 1;
      }
      if (!(v & 128) || !(s->flags & 8))
        flag(&s->flags, 1, v & 128, 0x10);
    } else if (pos == 9 || pos == 53) {
      if (s->flags & 64) {
        int t = unpack_half(v, !!(s->flags & 32), 0);
        if (pos == 9) {
          flag(&s->flags, 0x20000, 0, 0x10);
          paired(state, 14, &s->hold, &s->second_hold, t);
        } else {
          flag(&s->flags, 0x100000, 0, 0x10);
          paired(state, 6, &s->second_hold, &s->hold, t);
        }
      } else if (pos == 9)
        flag(&s->flags, 0x200, v, 0x10);
    } else if (pos == 5) {
      if (!(v & 2) && (s->flags & 0x800))
        flag(&s->flags, 0x400, 0, 0x10);
      flag(&s->flags, 0x800, v & 2, 0x10);
      flag(&state->runtime.flags, 0x40, v & 0x80, 0x40);
    } else if (pos == 7) {
      if (i + 1 == length || data[i + 1] >= 60 || v >= 100)
        return 0x87;
      unsigned mins = v * 60 + data[++i];
      uint32_t deadline = mins ? (state->wall / 60 + mins) * 60 : 0;
      if (s->hold_until != deadline) {
        s->hold_until = deadline;
        dirty |= 0x10;
      }
    } else if (pos == 10) {
      if (v >= 100)
        return 0x87;
      uint32_t end = (state->wall / 86400 + v + 1) * 86400;
      if (s->expires != end) {
        s->expires = end;
        dirty |= 0x10;
      }
    } else if (pos == 11 || pos == 12) {
      if (i + 1 == length)
        return 0x87;
      unsigned tenths = data[++i];
      int temp = v < 100 && tenths < 10
                     ? from_tenths(v * 10 + tenths, !!(s->flags & 32), 0)
                     : MISSING;
      uint8_t *run = (uint8_t *)&state->runtime;
      run[42] = temp;
      run[43] = (uint16_t)temp >> 8;
      for (unsigned j = 0; j < 4; j++)
        run[44 + j] = state->uptime >> (8 * j);
    } else if (pos == 13) {
      if (i + 1 == length)
        return 0x87;
      neo_target(state, from_tenths(v * 10 + data[++i], !!(s->flags & 32), 0));
    } else if (pos == 15) {
      neo_secondary_target(state, unpack_half(v, !!(s->flags & 32), 0));
    } else if (pos == 22) {
      if (v >= 100 || i + 1 >= length || data[i + 1] >= 100)
        return 0x87;
      uint8_t b = data[++i];
      if (cfg[74] != v || !b)
        dirty |= 0x10;
      cfg[74] = v;
      cfg[75] = b;
    } else if (pos == 48) {
      if (i + 1 == length || v >= 24 || data[i + 1] >= 60)
        return 0x87;
      unsigned mins =
          remaining(state->wall, s->expires, 1052639) / 1440 * 1440 + v * 60 +
          data[++i];
      if (mins >= 1052640)
        return 0x87;
      deadline(&s->expires, mins ? (state->wall / 60 + mins) * 60 : 0);
    } else if (pos == 8 || pos == 14 || pos == 23 || pos == 49) {
      return 0x87;
    } else if (pos == 37) {
      set_byte(cfg + 7, 1, 0x10);
      flag(&s->flags, 128, v & 4, 0x10);
      if ((v & 8) && !(s->flags & 0x400))
        flag(&s->flags, 0x800, 1, 0x10);
      flag(&s->flags, 0x400, v & 8, 0x10);
      operation(s, !(v & 16));
      flag(&s->flags, 0x40000, v & 32, 0x10);
    } else if (pos == 43) {
      operation(s, 0);
      if (v >= 128 && v <= 158 && (v - 128) % 10 == 0)
        set_byte(cfg + 95, (v - 128) / 10, 0x10);
    } else if (pos == 45) {
      set_byte(cfg + ((s->flags & 64) ? 93 : 94), v, 0x10);
    } else if (pos == 35) {
      unsigned index = v & 31;
      if (cfg[5] != index) {
        cfg[5] = index > 4 ? 0 : index;
        dirty |= 0x90;
      }
      set_byte(cfg + 96, v & 0xc0, 0x90);
    } else if (pos == 6) {
      unsigned before = s->flags;
      s->flags = (before & ~0x1040u) | ((v & 1) << 6) | ((v & 4) << 10);
      if (before != s->flags)
        dirty |= 0x10;
      unsigned group = (v & 32) ? 3 : (v & 64) ? 1 : (v & 128) ? 2 : 0;
      if (!group && !(v & 1))
        group = s->grouping ? s->grouping : 1;
      set_byte(&s->grouping, group, 0x10);
    }
  }
  return 0;
}

// 0x08025170 uses the serialised byte as the basis for a bit change.
uint8_t status_bit(Snapshot *state, unsigned block, unsigned offset,
                   unsigned bit, unsigned value) {
  if (offset > 64 || bit > 7)
    return 0x89;
  if (block != 0x101 && block != 0x10a)
    return 0x8d;
  // Single-byte reads cannot split these compound report fields.
  if (block == 0x10a &&
      (offset == 26 || offset == 30 || offset == 50 || offset == 54))
    return 0x8d;
  if (block == 0x101 &&
      ((offset >= 19 && offset <= 21) || offset == 29 || offset == 30)) {
    ((uint8_t *)&state->runtime)[69]++;
    return 0x8d;
  }
  uint8_t report[60];
  if (neo_report(block, report, state) || offset >= report[0])
    return 0x8d;
  uint8_t v = (report[offset + 1] & ~(1u << bit)) | (!!value << bit);
  return status_write(state, block, offset, 1, &v) ? 0x8d : 0;
}

void neo_hold_targets(int primary, int secondary_value) {
  Settings *s = &snapshot.settings;
  paired(&snapshot, 14, &s->hold, &s->second_hold, primary);
  paired(&snapshot, 6, &s->second_hold, &s->hold, secondary_value);
}

// v35 0x0801c4b4 rechecks active setpoints against the current units,
// sensor mode and installer limits. Disabled slots retain their contents.
void neo_normalise(Snapshot *st) {
  Settings *s = &st->settings;
  uint8_t *cfg = (uint8_t *)s;
  static const uint8_t fields[][2] = {
      {120, 38}, {34, 34}, {32, 36}, {36, 10}, {90, 8}, {18, 6}, {114, 14},
      {16, 4}, {20, 3}, {22, 9}, {28, 7}, {116, 15}, {30, 5}};
  for (unsigned i = 0; i < sizeof fields / sizeof fields[0]; i++) {
    unsigned pos = fields[i][0], field = fields[i][1];
    int16_t value = cfg[pos] | cfg[pos + 1] << 8;
    if (field == 38 && value == MISSING) value = 0;
    if (field == 14 || field == 15 || field == 9) {
      int other = field == 14 ? s->hold : field == 15 ? s->hold_override : s->override;
      value = companion(st, field, value, other);
    }
    set_word(cfg + pos, adjusted(st, field, value, 1), field == 36 ? 0x90 : 0x10);
  }
  for (unsigned day = 0; day < 7; day++)
    for (unsigned slot = 0; slot < 6; slot++) {
      Period *p = &s->heating[day][slot];
      if (p->hour >= 24) continue;
      int t = adjusted(st, 2, p->temperature, 0);
      if (p->temperature != t) {
        p->temperature = t;
        dirty |= 1u << (24 + day);
        mark_report(0x102 + day / 2);
      }
    }
}
