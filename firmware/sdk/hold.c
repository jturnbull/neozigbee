// Dispatcher state 9, 0x0801ef68. The timer selects an output first,
// whereas a heating hold selects the duration then its setpoint.
#include "hold.h"
#include "screen.h"
#include "lcd.h"
#include "temperature_units.h"
#include "tempmath.h"

typedef struct {
  uint16_t enabled, selected;
} Menu;
void navigate(Display *, Menu *, int, uint16_t, uint16_t);
void display_reset(Display *, int);
void ui_number(Display *, uint8_t, unsigned, int, int);
void ui_pair(Display *, unsigned, unsigned);
void neo_temperature(Display *, int, int);

enum { DURATION = 1, TARGET, OUTPUT, ACTION };
typedef struct {
  uint8_t stage;
  uint16_t minutes;
  int16_t value;
  uint8_t on;
  int16_t low, high;
  uint8_t channel;
} Hold;
static Hold hold;
static Menu choice;

uint8_t neo_hold_active(void) { return hold.stage; }

static int level(int field, int value, int direction) {
  Context context = {.mode = snapshot.settings.reserved[0]};
  return field_value(field, value, !!(snapshot.settings.flags & 32), 0,
                     direction, &context);
}
static void duration(void) {
  ui_number(&neo_display, hold.minutes / 60, 14, 1, 0);
  ui_number(&neo_display, hold.minutes % 60, 18, 1, 0);
}
static void edit_duration(void) {
  hold.stage = DURATION;
  display_icon(&neo_display, 23, 1, 0);
  for (unsigned i = 14; i <= 20; i += 2)
    display_digit(&neo_display, i, 1, 1);
}
static void blink_target(void) {
  for (unsigned i = 6; i <= 10; i += 2)
    display_digit(&neo_display, i, 1, 1);
  display_icon(&neo_display, 40, 1, 1);
}

void neo_hold_open(void) {
  Settings *s = &snapshot.settings;
  Display *d = &neo_display;
  display_reset(d, 0);
  display_icon(d, 1, 1, 0);
  hold = (Hold){.on = !!(snapshot.runtime.flags & 16)};
  if ((s->flags & 1) && s->hold_until > snapshot.wall) {
    unsigned mins = (s->hold_until - snapshot.wall + 59) / 60;
    hold.minutes = mins > 5999 ? 5999 : mins;
  }
  display_icon(d, 92, 1, 0);
  display_icon(d, 90, 1, 0);
  duration();
  display_icon(d, 75, 1, 0);
  if (!(s->flags & 64)) {
    hold.stage = OUTPUT;
    display_icon(d, 23, 1, 0);
    ui_pair(d, hold.on, 0);
    return;
  }
  hold.channel = s->reserved[2];
  if (hold.channel != 1 && hold.channel != 2) {
    hold.stage = 0;
    return;
  }
  int second = hold.channel == 2, field = second ? 14 : 6;
  int t = second ? secondary_target(s, &snapshot.runtime)
                 : primary_target(s, &snapshot.runtime);
  hold.value = level(field, t, 0);
  if (!second && hold.value == MISSING)
    hold.value = s->default_level == MISSING ? 2680 : s->default_level;
  hold.low = level(field, -32766, 0);
  hold.high = level(field, 32766, 0);
  if (second)
    display_icon(d, 108, 1, 0);
  neo_temperature(d, hold.value, !!(s->flags & 32));
  if (s->flags & 1) {
    hold.stage = ACTION;
    choice = (Menu){0};
    navigate(d, &choice, 0, 0x108, 0x100);
    display_icon(d, 1, 1, 0);
  } else
    edit_duration();
}

static void save(void) {
  Settings *s = &snapshot.settings;
  uint32_t old = s->flags;
  uint32_t end = hold.minutes ? (snapshot.wall / 60 + hold.minutes) * 60 : 0;
  if (end != s->hold_until) {
    s->hold_until = end;
    dirty |= 16;
  }
  if (!hold.minutes)
    s->flags &= ~1u;
  else {
    s->flags |= 1;
    if (s->flags & 64) {
      neo_hold_targets(hold.channel == 1 ? hold.value : MISSING,
                       hold.channel == 2 ? hold.value : MISSING);
      s->flags &= ~0x120000u;
    } else
      s->flags = (s->flags & ~0x200u) | (hold.on << 9);
  }
  if (old != s->flags)
    dirty |= 16;
  hold.stage = 0;
}

static void confirm(void) {
  switch (hold.stage) {
  case ACTION:
    if (choice.selected == 256) {
      hold.minutes = 0;
      save();
    } else {
      edit_duration();
      navigate(&neo_display, &choice, 0, 2, 0);
    }
    break;
  case OUTPUT:
    edit_duration();
    ui_pair(&neo_display, hold.on, 2);
    break;
  case DURATION:
    for (unsigned i = 14; i <= 20; i += 2)
      display_digit(&neo_display, i, 0, 1);
    if (hold.minutes && (snapshot.settings.flags & 64)) {
      hold.stage = TARGET;
      blink_target();
    } else
      save();
    break;
  case TARGET:
    save();
    break;
  }
}

void neo_hold_event(unsigned code) {
  if (!hold.stage)
    return;
  if (code == 0x202 || code == 0x1003) {
    hold.stage = 0;
    return;
  }
  if (code == 0x141 || code == 0x144 || code == 0x148 || code == 0x150) {
    neo_repeat(20);
    return;
  }
  if (code == 0x1c1 || code == 0x1c4 || code == 0x1c8 || code == 0x1d0) {
    neo_repeat(2);
    code -= 0x40;
  }
  if (code == 0x182) {
    confirm();
    return;
  }
  int up = code == 0x190;
  if (hold.stage == ACTION) {
    int action = code == 0x181   ? 2
                 : code == 0x184 ? 1
                 : up            ? 3
                 : code == 0x188 ? 4
                                 : 0;
    if (action) {
      navigate(&neo_display, &choice, action, 0, 0);
      display_icon(&neo_display, 1, 1, 0);
    }
  } else if (up || code == 0x188) {
    switch (hold.stage) {
    case OUTPUT:
      hold.on ^= 1;
      ui_pair(&neo_display, hold.on, 0);
      break;
    case DURATION:
      hold.minutes = (hold.minutes + (up ? 30 : 5999)) % 6000 / 30 * 30;
      duration();
      break;
    case TARGET:
      // Both channels use field 6 for individual steps.
      hold.value = up && hold.value >= hold.high ? hold.low
                   : !up && hold.value <= hold.low
                       ? hold.high
                       : level(6, hold.value, up ? 1 : -1);
      neo_temperature(&neo_display, hold.value,
                      !!(snapshot.settings.flags & 32));
      blink_target();
      break;
    }
  }
}
