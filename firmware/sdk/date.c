// Local clock (0x0801ec5a) and holiday expiry (0x0801ed54).
#include "date.h"
#include "screen.h"
#include "lcd.h"

typedef struct {
  uint16_t enabled, selected;
} Menu;
void navigate(Display *, Menu *, int, uint16_t, uint16_t);
void display_reset(Display *, int);
void panel_edit(Display *, uint32_t, unsigned);
void panel_clock(Display *, unsigned, unsigned, const uint8_t *, uint32_t,
                 uint32_t, uint32_t);
uint32_t panel_boundary(uint32_t, unsigned, int);
uint32_t calendar_split(uint32_t, uint8_t *, uint8_t *, uint32_t);

enum { CLOCK = 32, HOLIDAY = 4, YEAR = 32, MINUTE = 2 };
static struct {
  uint8_t mode, field;
  uint32_t lower, upper, value;
  Menu menu;
} date;

uint8_t neo_date_active(void) { return date.mode; }

static void start(void) {
  display_reset(&neo_display, 0);
  display_icon(&neo_display, 23, 1, 0);
  if (date.mode == CLOCK) {
    display_icon(&neo_display, 9, 1, 0);
  } else {
    display_icon(&neo_display, 97, 1, 0);
    display_icon(&neo_display, 59, 1, 0);
    display_icon(&neo_display, 2, 1, 0);
  }
  date.field = YEAR;
  panel_edit(&neo_display, date.value, date.field);
}

void neo_date_open(unsigned bit) {
  if (bit != CLOCK && bit != HOLIDAY)
    return;
  Settings *s = &snapshot.settings;
  date.mode = bit;
  date.value = snapshot.wall;
  // Retain the v35 editor range, including dates before this SDK build.
  date.lower = bit == CLOCK ? 762016865u : snapshot.wall;
  date.upper = bit == CLOCK ? 0xbc19137fu : snapshot.wall + 0x3c3b844u;
  if (bit == HOLIDAY && (s->flags & 8)) {
    date.field = 0;
    if (s->expires > date.lower)
      date.value = s->expires > date.upper ? date.upper : s->expires;
    uint8_t t[3], d[4];
    calendar_split(snapshot.wall, t, d, 0);
    uint8_t clock[] = {t[2], t[1], t[0], d[3], d[2], d[1], d[0]};
    display_reset(&neo_display, 0);
    panel_clock(&neo_display, 2, s->grouping, clock, snapshot.wall, s->expires, 0);
    date.menu.selected = 256;
    navigate(&neo_display, &date.menu, 0, 0x108, 256);
    display_icon(&neo_display, 2, 1, 0);
  } else
    start();
}

static void save(void) {
  Settings *s = &snapshot.settings;
  uint32_t old = s->flags;
  if (date.mode == CLOCK) {
    if (!neo_set_time(&snapshot, date.value))
      return;
    s->flags |= 0x2000;
  } else if (!date.field) {
    s->flags &= ~8u;
  } else {
    neo_expire(s, snapshot.wall, date.value);
    if (s->level != s->default_level) {
      s->level = s->default_level;
      dirty |= 16;
    }
    if (date.value <= snapshot.wall)
      s->flags &= ~8u;
    else if (!(s->flags & 8))
      s->flags = (s->flags | 8) & ~1u;
  }
  if (old != s->flags)
    dirty |= 16;
  date.mode = 0;
}

void neo_date_event(unsigned code) {
  if (!date.mode)
    return;
  if (code == 0x202 || code == 0x1003 || code == 0x1005) {
    date.mode = 0;
    return;
  }
  if (date.mode == CLOCK && ((code & 31) == 1 || (code & 31) == 4))
    return;
  if (code == 0x141 || code == 0x144 || code == 0x148 || code == 0x150) {
    neo_repeat(20);
    return;
  }
  if (code == 0x1c1 || code == 0x1c4 || code == 0x1c8 || code == 0x1d0) {
    neo_repeat(2);
    code -= 0x40;
  }
  unsigned field = date.field;
  if (code == 0x182) {
    if (!field && date.menu.selected == 8) {
      start();
      return;
    }
    if (field <= MINUTE) {
      save();
      return;
    }
    uint32_t first = panel_boundary(date.value, field, 0);
    uint32_t last = panel_boundary(date.value, field, 1);
    if (first > date.lower)
      date.lower = first;
    if (last < date.upper)
      date.upper = last;
    date.field >>= 1;
  } else if (!field) {
    int action = code == 0x181 ? 2 : code == 0x184 ? 1 :
                 code == 0x188 ? 4 : code == 0x190 ? 3 : 0;
    if (action) {
      navigate(&neo_display, &date.menu, action, 0, 0);
      display_icon(&neo_display, 2, 1, 0);
    }
    return;
  } else if (code == 0x188) {
    uint32_t prev = panel_boundary(date.value, field, 0) - 1;
    date.value = panel_boundary(prev < date.lower ? date.upper : prev, field, 0);
    if (date.value < date.lower)
      date.value = date.lower;
  } else if (code == 0x190) {
    uint32_t next = panel_boundary(date.value, field, 1) + 1;
    date.value = next > date.upper ? date.lower : next;
  } else
    return;
  panel_edit(&neo_display, date.value, date.field);
}
