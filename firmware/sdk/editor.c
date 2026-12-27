// Local programme editor, v35 dispatcher state 8 (0x0801f376).
#include "editor.h"
#include "defaults.h"
#include "persistence.h"
#include "hold.h"
#include "date.h"
#include "screen.h"
#include "lcd.h"
#include "temperature_units.h"
#include "tempmath.h"

void display_reset(Display *, int);
void neo_temperature(Display *, int, int);
void ui_indicators(Display *, unsigned, unsigned);
void ui_indicator(Display *, unsigned);
void ui_position(Display *, unsigned, unsigned);
void ui_number(Display *, uint8_t, unsigned, int, int);
void ui_pair(Display *, unsigned, unsigned);

enum { DAY = 1, PERIOD, HOUR, MINUTE, TEMPERATURE };
typedef struct {
  uint8_t stage, day, slot, last, done, previous, end;
  Period heat[6];
  Interval timer[4];
  int16_t low, high;
} Editor;
static Editor edit;
static uint16_t timeout;

static int heating(void) { return snapshot.settings.flags & 64; }
static int fahrenheit(void) { return !!(snapshot.settings.flags & 32); }
static int level(int value, int direction) {
  Context ctx = {0};
  return field_value(2, value, fahrenheit(), 0, direction, &ctx);
}
static void days(void) {
  Display *d = &neo_display;
  unsigned group = snapshot.settings.grouping;
  int all = group == 3, grouped = group == 1 || all;
  int first = grouped ? all || edit.day != 7 : edit.day;
  int last = all || edit.day == 7;
  display_days(d, first, last, grouped, 0);
  display_days(d, edit.stage == DAY ? first : 0, edit.stage == DAY ? last : 0,
               grouped, 1);
}
static void draw(void) {
  Display *d = &neo_display;
  // v35 changes the hour in place. Selecting 24 blanks the digits but
  // keeps the decimal point and unit icons until the period is confirmed.
  if (edit.stage != HOUR)
    display_reset(d, 0);
  else
    display_reset(d, 2);
  display_icon(d, 3, 1, 0);
  display_icon(d, 23, 1, 0);
  days();
  if (edit.stage == DAY)
    return;
  unsigned n = edit.slot;
  int heat = heating(), select = edit.stage == PERIOD;
  if (heat && edit.last == 3) {
    if (select)
      ui_indicators(d, 31, n);
    else
      ui_indicator(d, n);
  } else if (select)
    ui_position(d, 1, n);
  else
    display_digit(d, 27, n + 1, 2);
  if (n == edit.done)
    return;
  unsigned h, m;
  int valid = 1;
  if (heat) {
    Period *p = &edit.heat[n];
    h = p->hour;
    m = p->minute;
    valid = p->temperature != MISSING;
  } else {
    Interval *p = &edit.timer[n];
    h = edit.end ? p->end_hour : p->start_hour;
    m = edit.end ? p->end_min : p->start_min;
    valid = p->start_hour < 24 && p->start_min < 60;
    ui_pair(d, !edit.end, 2);
  }
  display_icon(d, 75, 1, 0);
  if (valid && h < 24 && m < 60) {
    ui_number(d, h, 14, 1, 0);
    ui_number(d, m, 18, 1, 0);
    if (heat)
      neo_temperature(d, edit.heat[n].temperature, fahrenheit());
  } else {
    for (unsigned i = 14; i <= 20; i += 2)
      display_digit(d, i, 32, 0);
    if (heat)
      for (unsigned i = 6; i <= 10; i += 2)
        display_digit(d, i, 32, 0);
  }
  if (edit.stage >= HOUR) {
    unsigned start = edit.stage == HOUR ? 14 : edit.stage == MINUTE ? 18 : 6;
    for (unsigned i = start; i <= start + (start == 6 ? 4 : 2); i += 2)
      display_digit(d, i, 1, 1);
    if (start == 6)
      display_icon(d, 40, 1, 1);
  }
}

static void load_day(void) {
  unsigned row = edit.day % 7;
  edit.stage = PERIOD;
  if (heating()) {
    for (unsigned i = 0; i < 6; i++)
      edit.heat[i] = snapshot.settings.heating[row][i];
  } else
    for (unsigned i = 0; i < 4; i++)
      edit.timer[i] = snapshot.settings.timers[row][i];
}
static void save_day(void) {
  Settings *s = &snapshot.settings;
  int timer = !heating();
  ChangeState state = {timer ? (uint8_t *)s->timers : (uint8_t *)s->heating,
                       &dirty, reports};
  if (update_row(&state, edit.day,
                 timer ? (uint8_t *)edit.timer : (uint8_t *)edit.heat, timer)) {
    uint8_t *group = (uint8_t *)s + 93 + timer;
    if (*group) {
      *group = 0;
      dirty |= 16;
    }
  }
  edit.stage = 0;
}

static void confirm(void) {
  unsigned n = edit.slot;
  if (edit.stage == DAY) {
    load_day();
    return;
  }
  if (n == edit.done) {
    save_day();
    return;
  }
  int heat = heating();
  if (edit.stage == PERIOD) {
    if (heat) {
      if (edit.heat[n].hour >= 24)
        edit.heat[n] = (Period){24, 0, 3490};
    } else {
      Interval *p = &edit.timer[n];
      if (p->start_hour >= 24 || p->end_hour >= 24)
        *p = (Interval){24, 0, 24, 0};
      edit.previous = edit.end;
      edit.end = 0;
    }
    edit.stage = HOUR;
    return;
  }
  if (edit.stage == HOUR) {
    if (heat) {
      if (edit.heat[n].hour < 24) {
        edit.stage = MINUTE;
        return;
      }
      edit.heat[n].minute = 0;
    } else {
      Interval *p = &edit.timer[n];
      if ((edit.end ? p->end_hour : p->start_hour) < 24) {
        edit.stage = MINUTE;
        return;
      }
      *p = (Interval){24, 0, 24, 0};
    }
  } else if (edit.stage == MINUTE) {
    if (heat) {
      edit.stage = TEMPERATURE;
      return;
    }
    if (!edit.end) {
      edit.end = 1;
      edit.stage = HOUR;
      return;
    }
  }
  edit.end = edit.previous;
  edit.stage = PERIOD;
}

static void change(int up) {
  unsigned n = edit.slot;
  if (edit.stage == PERIOD) {
    if (!heating() && n != edit.done)
      edit.end ^= 1;
  } else if (edit.stage == TEMPERATURE) {
    int t = edit.heat[n].temperature;
    edit.heat[n].temperature = up && t >= edit.high   ? edit.low
                               : !up && t <= edit.low ? edit.high
                                                      : level(t, up ? 1 : -1);
  } else if (edit.stage == HOUR || edit.stage == MINUTE) {
    uint8_t *pair = heating() ? (uint8_t *)&edit.heat[n]
                              : (uint8_t *)&edit.timer[n] + 2 * edit.end;
    if (edit.stage == HOUR)
      pair[0] =
          up ? (pair[0] >= 24 ? 0 : pair[0] + 1) : (pair[0] ? pair[0] - 1 : 24);
    else
      pair[1] = up ? (pair[1] >= 55 ? 0 : pair[1] + 5)
                   : (pair[1] < 5 ? 55 : pair[1] - 5);
  }
}

// State 63 leads to state 2 after the two-second segment check.
// Defer replacing the settings record until the user confirms the mode.
static uint8_t splash, mode;
extern NeoConfig neo_config;
void neo_mode_open(void) {
  if (neo_editor_active() || snapshot.settings.flags & 256)
    return;
  timeout = 0;
  splash = 80;
  display_reset(&neo_display, 1);
}

static void mode_event(unsigned code) {
  Settings *s = &snapshot.settings;
  if (code == 0x202 || code == 0x1003) {
    mode = 0;
    return;
  }
  if (code == 0x182) {
    neo_defaults(s);
    if (mode == 2)
      s->flags &= ~64u;
    uint16_t day = snapshot.wall / 86400;
    ((uint8_t *)s)[44] = day;
    ((uint8_t *)s)[45] = day >> 8;
    for (unsigned i = 0; i < sizeof neo_config.tail; i++)
      neo_config.tail[i] = 0;
    dirty |= 0x7f7f0010;
    mode = 0;
    return;
  }
  if (code == 0x181 || code == 0x184 || code == 0x188 || code == 0x190) {
    mode = 3 - mode;
    ui_position(&neo_display, 3, mode - 1);
  }
}

uint8_t neo_editor_active(void) {
  return splash || mode || edit.stage || neo_hold_active() || neo_date_active();
}
void neo_editor_open(unsigned bit) {
  if (neo_editor_active())
    return;
  timeout = 800;
  if (bit == 2) {
    neo_hold_open();
    return;
  }
  if (bit == 4 || bit == 32) {
    neo_date_open(bit);
    return;
  }
  if (bit != 8)
    return;
  edit = (Editor){
      .stage = DAY, .day = 1, .low = level(-32766, 0), .high = level(32766, 0)};
  int six = heating() && (snapshot.settings.flags & 4096);
  edit.last = six ? 5 : 3;
  edit.done = heating() && !six ? 4 : 6;
  if (snapshot.settings.grouping == 3) {
    edit.day = 7;
    load_day();
  }
  draw();
}
void neo_editor_event(unsigned code) {
  if (!neo_editor_active())
    return;
  if (splash)
    return;
  if (mode) {
    mode_event(code);
    return;
  }
  if (code == 0x101) {
    timeout = 0;
    return;
  }
  if (code == 0x100) {
    timeout = 800;
    return;
  }
  if (neo_hold_active()) {
    neo_hold_event(code);
    return;
  }
  if (neo_date_active()) {
    neo_date_event(code);
    return;
  }
  if (code == 0x202 || code == 0x1003 || code == 0x1005) {
    edit.stage = 0;
    return;
  }
  if (code == 0x141 || code == 0x144 || code == 0x148 || code == 0x150) {
    neo_repeat(20);
    return;
  }
  if (code >= 0x1c1 && code <= 0x1d0) {
    neo_repeat(2);
    code -= 0x40;
  }
  if (code == 0x182)
    confirm();
  else if (code == 0x181 || code == 0x184) {
    int right = code == 0x184;
    if (edit.stage == DAY) {
      if (snapshot.settings.grouping == 1)
        edit.day = edit.day == 1 ? 7 : 1;
      else
        edit.day = (edit.day + (right ? 0 : 5)) % 7 + 1;
    } else if (edit.stage == PERIOD) {
      unsigned n = edit.slot;
      edit.slot = right ? (n < edit.last    ? n + 1
                           : n == edit.done ? 0
                                            : edit.done)
                        : (!n              ? edit.done
                           : n > edit.last ? edit.last
                                           : n - 1);
    }
  } else if (code == 0x188 || code == 0x190)
    change(code == 0x190);
  else
    return;
  if (edit.stage)
    draw();
}
void neo_editor_tick(void) {
  if (splash && !--splash) {
    mode = heating() ? 1 : 2;
    display_reset(&neo_display, 0);
    display_icon(&neo_display, 8, 1, 0);
    ui_position(&neo_display, 3, mode - 1);
  }
  if (timeout && !--timeout)
    neo_editor_event(0x202);
}
