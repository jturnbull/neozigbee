#include PLATFORM_HEADER
#include "stack/include/ember.h"
#include "hal/hal.h"
#include "screen.h"
#include "lcd.h"
#include "editor.h"
#include "persistence.h"
#include "sensors.h"
#include "peripherals.h"
#include "join.h"
#include "temperature_units.h"
#include "tempmath.h"

typedef struct {
  uint16_t enabled, selected;
} Menu;
void navigate(Display *, Menu *, int, uint16_t, uint16_t);
void display_reset(Display *, int);
void ui_number(Display *, uint8_t, unsigned, int, int);
void ui_mode(Display *, unsigned);
void ui_pair(Display *, unsigned, unsigned);
void panel_clock(Display *, unsigned, unsigned, const uint8_t *, uint32_t,
                 uint32_t, uint32_t);
typedef struct {
  uint8_t armed, raw;
  uint16_t repeat, timeout;
} Keys;
static Keys keys;
static Menu menu;
static uint16_t backlight, alternate;
static uint8_t installer, i2c, phase;

// 0x0802006e, 0x08020152. Show missing and out-of-range readings separately.
static void tenths(Display *d, int t) {
  int blink = t != MISSING && (t < 0 || t >= 1000);
  if (t == MISSING) {
    for (unsigned i = 6; i <= 10; i += 2)
      display_digit(d, i, 32, 0);
  } else {
    t = t < 0 ? 0 : t >= 1000 ? 999 : t;
    ui_number(d, t / 10, 6, 1, 0);
    ui_number(d, t % 10, 10, 0, 0);
  }
  for (unsigned i = 6; i <= 10; i += 2)
    display_digit(d, i, blink, 1);
  display_icon(d, 40, 1, 0);
  display_icon(d, 40, blink, 1);
}
void neo_temperature(Display *d, int raw, int fahrenheit) {
  tenths(d, to_tenths(raw, fahrenheit, 0));
  display_icon(d, 52, !fahrenheit, 0);
  display_icon(d, 53, fahrenheit, 0);
}

// 0x0802024c and 0x0802028a.
void neo_indicators(Display *d, unsigned flags, unsigned uptime,
                    unsigned heat) {
  display_icon(d, 105,
               ((flags & 0x2000) && uptime < 10) || (flags & 0x1100) == 0x1100,
               0);
  if (((flags & 0x2000) && uptime < 10) || (flags & 0x1100) == 0x1100)
    display_icon(d, 105, 0, 1);
  display_icon(d, 101, 0, 0);
  display_icon(d, 96, 0, 0);
  display_icon(d, 96, 0, 1);
  display_icon(d, 108, 0, 0);
  display_icon(d, 108, 0, 1);
  ui_pair(d, 0, 1);
  if (!heat)
    ui_pair(d, flags & 16, 2);
  else if (flags & 32)
    display_icon(d, 101, 1, 0);
  else if ((flags & 10) == 10)
    display_icon(d, 96, 1, 0);
  else if ((flags & 9) == 9) {
    display_icon(d, 96, 1, 0);
    display_icon(d, 96, 1, 1);
  } else if ((flags & 12) == 12)
    display_icon(d, 108, 1, 0);
}

// SET 01 (0x0801fcf0). A steady network icon takes priority over blinking.
void neo_set01(Display *d, unsigned flags) {
  display_reset(d, 0);
  display_icon(d, 8, 1, 0);
  ui_number(d, 1, 14, 1, 0);
  display_digit(d, 14, 1, 1);
  display_digit(d, 16, 1, 1);
  display_icon(d, 23, !(flags & 0x700), 0);
  display_icon(d, 105, flags & 0x700, 0);
  display_icon(d, 105, !(flags & 0x100) && (flags & 0x600), 1);
}

// Dispatcher state 4, 0x0801e5e2. The editor retains the initial bounds,
// but increments use live settings and the primary field even on channel 2.
typedef struct {
  uint8_t channel, reserved;
  int16_t value, low, high;
} Setpoint;
static uint16_t edit_timeout;
Setpoint neo_edit;

void neo_setpoint(unsigned code) {
  Settings *s = &snapshot.settings;
  Runtime *r = &snapshot.runtime;
  uint8_t *cfg = (uint8_t *)s;
  int f = !!(s->flags & 32);
  int manual = r->mode >= 2 && r->mode <= 4;
  int field = manual ? 5 : r->mode == 5 ? 7 : 3;
  Context ctx = {
      cfg[32] | cfg[33] << 8, r->current, s->default_level, s->hold, r->second,
      s->second_hold,         cfg[5]};
  Setpoint *e = &neo_edit;
  switch (code) {
  case 0x201: {
    display_reset(&neo_display, 0);
    int second = cfg[7] == 2;
    e->channel = second ? 2 : 1;
    e->value = e->low = e->high = MISSING;
    if (second)
      display_icon(&neo_display, 108, 1, 0);
    if (!second || (s->flags & 128)) {
      e->value = second ? secondary_target(s, r) : primary_target(s, r);
      if (second)
        field = r->mode == 5 ? 15 : r->mode == 6 ? 9 : 0;
      e->low = field_value(field, -32766, f, 0, 0, &ctx);
      e->high = field_value(field, 32766, f, 0, 0, &ctx);
      display_icon(&neo_display, 23, 1, 0);
    }
    break;
  }
  case 0x1c8:
  case 0x1d0:
    keys.repeat = 2;
    // fall through
  case 0x188:
  case 0x190: {
    int up = !!(code & 16);
    if (manual || (up ? e->value < e->high : e->value > e->low))
      e->value = field_value(field, e->value, f, 1, up ? 1 : -1, &ctx);
    else
      e->value = up ? e->low : e->high;
    break;
  }
  case 0x148:
  case 0x150:
    keys.repeat = 20;
    return;
  case 0x100:
    edit_timeout = 200;
    return;
  case 0x182:
    if (e->channel == 2)
      neo_secondary_target(&snapshot, e->value);
    else
      neo_target(&snapshot, e->value);
    // fall through
  case 0x202:
  case 0x1003:
    e->channel = 0;
    edit_timeout = 0;
    return;
  default:
    return;
  }
  neo_temperature(&neo_display, e->value, f);
}

// 0x0801eb30 and dispatcher states 11 (create) and 12 (unlock).
// Each half of the PIN is an independently wrapping decimal pair.
typedef struct {
  uint8_t index, pair[2];
} Pin;
static Pin pin;
static unsigned char pin_page;
void neo_pin(unsigned code) {
  Settings *s = &snapshot.settings;
  uint8_t *cfg = (uint8_t *)s;
  switch (code) {
  case 0x201:
    pin_page = (s->flags & 256) ? 12 : 11;
    pin = (Pin){0};
    display_reset(&neo_display, 0);
    display_icon(&neo_display, 48, 1, 0);
    display_icon(&neo_display, 23, pin_page == 11, 0);
    break;
  case 0x202:
  case 0x1003:
    pin_page = 0;
    return;
  case 0x148:
  case 0x150:
    keys.repeat = 20;
    return;
  case 0x181:
  case 0x184:
    pin.index ^= 1;
    break;
  case 0x182:
    if (!pin.index) {
      pin.index = 1;
      break;
    }
    if (pin_page == 11) {
      if (pin.pair[0] || pin.pair[1]) {
        cfg[74] = pin.pair[0];
        cfg[75] = pin.pair[1];
        s->flags |= 256;
        dirty |= 0x10;
      }
    } else if (cfg[74] == pin.pair[0] && cfg[75] == pin.pair[1]) {
      s->flags &= ~256u;
      dirty |= 0x10;
    }
    pin = (Pin){0};
    pin_page = 0;
    return;
  case 0x1c8:
  case 0x1d0:
    keys.repeat = 2;
    // fall through
  case 0x188:
  case 0x190:
    pin.pair[pin.index] = (pin.pair[pin.index] + ((code & 16) ? 1 : 99)) % 100;
    break;
  default:
    return;
  }
  for (unsigned i = 0; i < 2; i++) {
    unsigned slot = 14 + 4 * i;
    ui_number(&neo_display, pin.pair[i], slot, 1, 0);
    display_digit(&neo_display, slot, pin.index == i, 1);
    display_digit(&neo_display, slot + 2, pin.index == i, 1);
  }
}

// Heating and timer feature records at 0x08020658 and 0x080206c0.
// Low is a field identifier for temperature and difference records.
enum {
  DIFFERENCE = 4,
  ABSOLUTE = 8,
  READ_ONLY = 16,
  ALLOW_MISSING = 32,
  LINKED = 64
};
typedef struct {
  uint8_t low, high, flags;
} Feature;
static const Feature features[] = {
    {1, 1, LINKED},    {34, 0, DIFFERENCE}, {4, 0, ABSOLUTE | ALLOW_MISSING},
    {0, 15, 0},        {36, 0, DIFFERENCE}, {0, 4, 0},
    {10, 0, ABSOLUTE}, {0, 5, 0},           {0, 99, READ_ONLY},
    {0, 1, 0},         {8, 0, ABSOLUTE},    {0, 3, LINKED},
    {0, 1, LINKED}};
static const Feature timer_group = {1, 3, LINKED};
typedef struct {
  int16_t values[13], low, high;
  uint8_t index, count, unit, locked;
} Installer;
Installer neo_setup;

static const Feature *feature(unsigned i) {
  return neo_setup.count == 2 && i == 1 ? &timer_group : &features[i];
}

static int installer_temp(unsigned field, int value, int direction) {
  Context context = {0};
  return field_value(field, value, neo_setup.unit, 0, direction, &context);
}

static int word(const uint8_t *cfg) { return (int16_t)(cfg[0] | cfg[1] << 8); }

// 0x0801fb4c. The other options are staged while the user browses.
static uint16_t network_flags;
static void installer_open(void) {
  network_flags = snapshot.runtime.flags & 0x700;
  Settings *s = &snapshot.settings;
  uint8_t *cfg = (uint8_t *)s;
  Installer *p = &neo_setup;
  installer = 1;
  p->index = 0;
  p->values[0] = 1;
  if (!(s->flags & 64)) {
    p->count = 2;
    p->unit = 0;
    p->values[1] = s->grouping;
    return;
  }
  p->count = 13;
  p->unit = !!(s->flags & 32);
  p->values[1] = word(cfg + 34);
  p->values[2] = s->default_level;
  p->values[3] = cfg[39];
  p->values[4] = word(cfg + 32);
  p->values[5] = cfg[5];
  p->values[6] = word(cfg + 36);
  p->values[7] = cfg[38];
  p->values[8] = (uint16_t)word(cfg + 40) / 60;
  p->values[9] = !!(s->flags & 128);
  p->values[10] = s->second_level;
  p->values[11] = s->grouping;
  p->values[12] = 0;
}

// 0x0801fae2 and 0x0801fcf0.
static void installer_render(void) {
  Display *d = &neo_display;
  Installer *p = &neo_setup;
  for (unsigned i = 0; i < p->count; i++) {
    const Feature *f = feature(i);
    int v = p->values[i];
    if (f->flags & (ABSOLUTE | DIFFERENCE))
      v = installer_temp(f->low, v, 0);
    else
      v = v < f->low ? f->low : v > f->high ? f->high : v;
    p->values[i] = v;
  }
  unsigned i = p->index;
  const Feature *f = feature(i);
  int v = p->values[i];
  p->low = f->low;
  p->high = f->high;
  p->locked = !!((f->flags & READ_ONLY) ||
                 ((f->flags & LINKED) && (snapshot.runtime.flags & 0x700)) ||
                 (i == 10 && !p->values[9]));
  if (i == 0) {
    neo_set01(d, snapshot.runtime.flags);
    return;
  }
  display_reset(d, 0);
  display_icon(d, 8, 1, 0);
  ui_number(d, i + 1, 14, 1, 0);
  display_digit(d, 14, 1, 1);
  display_digit(d, 16, 1, 1);
  display_icon(d, 23, !p->locked, 0);
  if (i == 12 || (f->flags & (ABSOLUTE | DIFFERENCE)))
    display_icon(d, 52 + p->unit, 1, 0);
  if (f->flags & (ABSOLUTE | DIFFERENCE)) {
    p->low = installer_temp(f->low, -32766, 0);
    p->high = installer_temp(f->low, 32766, 0);
    tenths(d, to_tenths(v, p->unit, f->flags & DIFFERENCE));
  } else
    ui_number(d, i == 12 ? p->unit : v, 6, 1, 0);
}

static void installer_word(uint8_t *dst, int v, unsigned change) {
  if (word(dst) == v)
    return;
  dst[0] = v;
  dst[1] = (uint16_t)v >> 8;
  dirty |= change;
}

// 0x0801fc10. Skip read-only feature 09 and preserve unedited settings.
static void installer_commit(void) {
  Settings *s = &snapshot.settings;
  uint8_t *cfg = (uint8_t *)s;
  int16_t *v = neo_setup.values;
  unsigned group = v[1];
  if (neo_setup.count == 13) {
    neo_set_units(&snapshot, neo_setup.unit);
    installer_word(cfg + 34, v[1], 0x10);
    installer_word(cfg + 16, v[2], 0x10);
    installer_word(cfg + 32, v[4], 0x90);
    installer_word(cfg + 36, v[6], 0x10);
    if (cfg[39] != v[3] || cfg[38] != v[7])
      dirty |= 0x10;
    cfg[39] = v[3];
    cfg[38] = v[7];
    if (cfg[5] != v[5])
      dirty |= 0x90;
    cfg[5] = v[5];
    if (!!(s->flags & 128) != v[9]) {
      s->flags ^= 128;
      dirty |= 0x10;
    }
    if (s->second_level != v[10]) {
      s->flags &= ~0x80000u;
      s->second_level = v[10];
      dirty |= 0x10;
    }
    group = v[11];
  }
  if (s->grouping != group || (s->flags & 16))
    dirty |= 0x10;
  s->grouping = group;
  s->flags &= ~16u;
}

// 0x0801fe78. Up/down browse pages. Left/right edit the selected value.
void neo_installer(unsigned code) {
  Installer *p = &neo_setup;
  unsigned i = p->index;
  if (code >= 0x1c1 && code <= 0x1d0) {
    keys.repeat = 2;
    code -= 64;
  }
  switch (code) {
  case 0x201:
    installer_open();
    break;
  case 0x141:
  case 0x144:
  case 0x148:
  case 0x150:
    keys.repeat = 20;
    return;
  case 0x181:
  case 0x184: {
    if (p->locked)
      return;
    if (i == 12) {
      p->unit ^= 1;
      break;
    }
    const Feature *f = feature(i);
    int dir = code == 0x181 ? -1 : 1;
    int v = p->values[i];
    if (!(f->flags & ALLOW_MISSING) && (dir > 0 ? v >= p->high : v <= p->low))
      v = dir > 0 ? p->low : p->high;
    else if (f->flags & (ABSOLUTE | DIFFERENCE))
      v = installer_temp(f->low, v, dir);
    else
      v += dir;
    p->values[i] = v;
    break;
  }
  case 0x188:
    p->index = i ? i - 1 : p->count - 1;
    break;
  case 0x190:
    p->index = i + 1 < p->count ? i + 1 : 0;
    break;
  case 0x182:
    if (i || p->locked) {
      installer_commit();
      installer = 0;
      return;
    }
    neo_join_start();
    break;
  case 0x2001:
    if (!i && (snapshot.runtime.flags & 0x100))
      installer = 0;
    break;
  case 0x202:
  case 0x1003:
    installer = 0;
    return;
  default:
    return;
  }
  installer_render();
}

// 0x0801c866, 0x0801c896, 0x0801c8ba. System bytes are persisted
// separately from the temperature and programme settings.
extern NeoConfig neo_config;
static const uint8_t profiles[] = {0, 10, 12, 15};
static uint8_t system_page, system_choice;
void neo_system_page(unsigned page, unsigned code) {
  uint8_t *system = neo_config.system;
  switch (code) {
  case 0x201:
    system_page = page;
    display_reset(&neo_display, 0);
    display_icon(&neo_display, 8, 1, 0);
    if (page == 14) {
      system_choice = 0;
      for (unsigned j = 1; j < 4; j++)
        if (system[4] == profiles[j])
          system_choice = j;
      ui_number(&neo_display, 1, 14, 1, 0);
      display_digit(&neo_display, 14, 1, 1);
      display_digit(&neo_display, 16, 1, 1);
      display_icon(&neo_display, 23, 1, 0);
    } else
      system_choice = system[5];
    break;
  case 0x182:
    if (page == 14) {
      if (system_choice && system[4] != profiles[system_choice]) {
        system[4] = profiles[system_choice];
        dirty |= 0x400;
      }
      if (snapshot.settings.flags & 16) {
        snapshot.settings.flags &= ~16u;
        dirty |= 0x10;
      }
    } else if (system_choice != system[5]) {
      system[5] = system_choice;
      dirty |= 0x400;
    }
    // fall through
  case 0x202:
  case 0x1003:
    system_page = 0;
    return;
  case 0x141:
  case 0x144:
  case 0x148:
  case 0x150:
    if (page == 14)
      keys.repeat = 20;
    return;
  case 0x1c1:
  case 0x1c4:
    if (page != 14)
      return;
    keys.repeat = 2;
    // fall through
  case 0x181:
  case 0x184:
  case 0x188:
  case 0x190:
    if (page == 3)
      system_choice = system_choice == 1 ? 2 : 1;
    else if (code & 1)
      system_choice = system_choice <= 1 ? 3 : system_choice - 1;
    else if (code & 4)
      system_choice = system_choice >= 3 ? 1 : system_choice + 1;
    break;
  default:
    return;
  }
  ui_number(&neo_display, page == 14 ? profiles[system_choice] : system_choice,
            6, 1, 0);
}

// Dispatcher state 5. Timer overrides edit the remaining minutes in tens.
unsigned panel_remaining(uint32_t now, uint32_t until);
static uint16_t hold_minutes;
static uint8_t timer_page;
void neo_timer_hold(unsigned code) {
  Settings *s = &snapshot.settings;
  switch (code) {
  case 0x201:
    timer_page = 1;
    hold_minutes =
        (s->flags & 1) ? panel_remaining(snapshot.wall, s->hold_until) : 0;
    display_reset(&neo_display, 0);
    display_icon(&neo_display, 92, 1, 0);
    display_icon(&neo_display, 90, 1, 0);
    display_icon(&neo_display, 75, 1, 0);
    display_icon(&neo_display, 23, 1, 0);
    for (unsigned i = 14; i <= 20; i += 2)
      display_digit(&neo_display, i, 1, 1);
    ui_pair(&neo_display, 1, 2);
    break;
  case 0x148:
  case 0x150:
    keys.repeat = 20;
    return;
  case 0x1c8:
  case 0x1d0:
    keys.repeat = 2;
    // fall through
  case 0x188:
  case 0x190:
    if (code & 16)
      hold_minutes = ((hold_minutes + 10) % 6000) / 10 * 10;
    else
      hold_minutes = (hold_minutes ? hold_minutes - 1 : 5999) / 10 * 10;
    break;
  case 0x182: {
    uint32_t end = hold_minutes ? (snapshot.wall / 60 + hold_minutes) * 60 : 0;
    uint32_t flags = s->flags;
    if (hold_minutes) {
      if (!(flags & 8))
        flags |= 1;
      flags |= 0x200;
    } else
      flags &= ~1u;
    if (s->hold_until != end || flags != s->flags)
      dirty |= 0x10;
    s->hold_until = end;
    s->flags = flags;
  }
  // fall through
  case 0x202:
  case 0x1003:
    timer_page = 0;
    edit_timeout = 0;
    return;
  default:
    return;
  }
  ui_number(&neo_display, hold_minutes / 60, 14, 1, 0);
  ui_number(&neo_display, hold_minutes % 60, 18, 1, 0);
}

// 0x0801ea04 and 0x0801baf0. Display the live combined reading, but
// calibrate against the current local probe with its old offset removed.
extern Sensors sensors;
int live_reading(Sensors *);
int calibrated(Sensors *, unsigned);
int primary_index(Sensors *);
static uint8_t calibration;
static int16_t reference;

static void probe_state(void) {
  uint8_t *cfg = (uint8_t *)&snapshot.settings;
  uint8_t *run = (uint8_t *)&snapshot.runtime;
  sensors.selector = cfg[5] < 5 ? cfg[5] : 0;
  sensors.unit = !!(cfg[0] & 32);
  sensors.correction_mode = neo_config.system[5];
  sensors.correction = word(run + 30);
  for (unsigned i = 0; i < 4; i++)
    sensors.offset[i] = word(cfg + 122 + 2 * i);
  sensors.flags = snapshot.runtime.flags;
  sensors.now = snapshot.uptime;
  sensors.combination = cfg[96];
  sensors.hub = word(run + 42);
  halCommonMemCopy(&sensors.stamp, run + 44, 4);
}

static void calibration_error(unsigned slot) {
  display_digit(&neo_display, 6, 32, 0);
  display_digit(&neo_display, 8, 32, 0);
  display_digit(&neo_display, slot, 32, 0);
  reference = MISSING;
}

void neo_calibration(unsigned code) {
  uint8_t *cfg = (uint8_t *)&snapshot.settings;
  uint8_t *run = (uint8_t *)&snapshot.runtime;
  int unit = !!(cfg[0] & 32);
  Context context = {0};
  switch (code) {
  case 0x201:
    calibration = 1;
    display_reset(&neo_display, 0);
    probe_state();
    reference = live_reading(&sensors);
    halCommonMemCopy(run + 42, &sensors.hub, 2);
    halCommonMemCopy(run + 44, &sensors.stamp, 4);
    if (reference == MISSING) {
      calibration_error(14);
      return;
    }
    ui_mode(&neo_display, cfg[5] == 2 ? 2 : 1);
    display_icon(&neo_display, 23, 1, 0);
    break;
  case 0x148:
  case 0x150:
    keys.repeat = 20;
    return;
  case 0x1d0:
  case 0x1c8:
    keys.repeat = 2;
    // fall through
  case 0x190:
  case 0x188: {
    if (reference == MISSING)
      return;
    int direction = code & 16 ? 1 : -1;
    int low = field_value(12, -32766, unit, 1, 0, &context);
    int high = field_value(12, 32766, unit, 1, 0, &context);
    if (direction > 0 && reference >= high)
      reference = low;
    else if (direction < 0 && reference <= low)
      reference = high;
    else
      reference = field_value(12, reference, unit, 1, direction, &context);
    break;
  }
  case 0x182: {
    if (reference == MISSING)
      return;
    probe_state();
    unsigned index = primary_index(&sensors);
    int raw = calibrated(&sensors, index);
    if (raw == MISSING) {
      calibration_error(10);
      return;
    }
    if (sensors.offset[index] != MISSING)
      raw -= sensors.offset[index];
    int16_t delta = reference - raw;
    if (delta != sensors.offset[index]) {
      installer_word(cfg + 122 + index * 2, delta, 0x10);
      sensors.offset[index] = delta;
      for (unsigned i = 0; i < 4; i++) {
        installer_word(run + 34 + 2 * i, MISSING, 0x40);
        sensors.stored[i] = MISSING;
      }
    }
    if (delta == MISSING) {
      calibration_error(10);
      return;
    }
  }
  // fall through
  case 0x202:
    calibration = 0;
    return;
  default:
    return;
  }
  neo_temperature(&neo_display, reference, unit);
}

void neo_clock_fault(void) {
  display_reset(&neo_display, 0);
  display_icon(&neo_display, 9, 1, 0);
  display_icon(&neo_display, 9, 1, 1);
  for (unsigned i = 14; i <= 20; i += 2)
    display_digit(&neo_display, i, 32, 0);
}

void neo_screen(Display *d, Snapshot *state, int cached, unsigned year) {
  Settings *s = &state->settings;
  Runtime *r = &state->runtime;
  uint8_t *run = (uint8_t *)r, *cfg = (uint8_t *)s;
  if (calibration || timer_page || system_page || neo_edit.channel ||
      pin_page || neo_editor_active())
    return;
  if (installer) {
    if (network_flags != (r->flags & 0x700)) {
      network_flags = r->flags & 0x700;
      neo_installer(0x2001);
    }
    return;
  }
  display_reset(d, 0);
  if (r->mode == 1) {
    // Show the actual membership in standby so a long SETUP press has
    // visible feedback even when the normal status screen hides this icon.
    display_icon(d, 105, r->flags & 0x700, 0);
    display_icon(d, 105, r->flags & 0x600, 1);
    navigate(d, &menu, 0, 0x31, 16);
    return;
  }
  int heat = s->flags & 64;
  int manual = r->mode == 3 || r->mode == 4;
  if (heat) {
    unsigned sel = cfg[5];
    static const uint8_t masks[] = {1, 4, 8, 9, 12};
    unsigned fault = sel < 5 ? run[48] & masks[sel] : 1;
    int floor = alternate && (sel == 3 || sel == 4);
    ui_mode(d, sel == 2 || floor ? 2 : 1);
    if (fault)
      ui_number(d, (fault & 1) ? 0xe0 : (fault & 8) ? 0xe1 : 0xe2, 6, 1, 1);
    else
      neo_temperature(d, floor ? (int16_t)(run[40] | run[41] << 8) : cached,
                      !!(s->flags & 32));
    display_icon(d, 100,
                 (cfg[96] == 64 || cfg[96] == 128) &&
                     (run[42] | run[43] << 8) == MISSING,
                 0);
    display_icon(d, 102, r->mode >= 2 && r->mode <= 4, 0);
  }
  neo_indicators(d, r->flags, state->uptime, heat);
  if (!heat && manual)
    ui_pair(d, 0, 1);
  uint8_t clock[] = {r->hour, r->minute, r->second_of_minute, r->day, run[74],
                     run[75], year};
  panel_clock(d, r->mode, s->grouping, clock, state->wall, s->expires,
              s->hold_until);
  navigate(d, &menu, 0, heat ? (s->grouping ? 15 : 3) : manual ? 0x31 : 15, 1);
  display_icon(d, 48, s->flags & 0x100, 0);
}

// 0x08023c3c and 0x08023ae4. Capture events in dispatch order.
unsigned neo_buttons(Keys *k, uint8_t sample, uint16_t *events) {
  unsigned old = k->raw & 31, n = 0;
  if (k->repeat && !--k->repeat && k->armed)
    events[n++] = 0x1c0 | old;
  if (k->timeout && !--k->timeout && old)
    k->armed = 0;
  if (sample == 255 || sample == 0x9f || k->raw == (sample & 0x9f))
    return n;
  k->raw = sample & 0x9f;
  unsigned now = k->raw & 31;
  k->repeat = 0;
  if (!old)
    events[n++] = 0x101;
  k->timeout = now ? 1200 : 0;
  if (!now) {
    if (k->armed)
      events[n++] = 0x180 | old;
    k->armed = 1;
    events[n++] = 0x100;
  } else if (old & ~now) {
    if (k->armed)
      events[n++] = 0x180 | old;
    k->armed = 0;
  } else if (k->armed)
    events[n++] = 0x140 | now;
  return n;
}

static void event(unsigned code) {
  if (neo_editor_active()) {
    neo_editor_event(code);
    if (code != 0x100 && code != 0x101)
      return;
  }
  if (code == 0x101) {
    edit_timeout = 0;
    GPIO_PBSET = 16;
    backlight = 0;
    return;
  }
  if (code == 0x100) {
    if (calibration)
      edit_timeout = reference == MISSING ? 80 : 800;
    else if (neo_edit.channel)
      neo_setpoint(code);
    else if (timer_page)
      edit_timeout = 200;
    else if (installer || pin_page || system_page == 14)
      edit_timeout = 800;
    backlight = 600;
    return;
  }
  display_reset(&neo_display, 3);
  if (neo_edit.channel) {
    neo_setpoint(code);
    return;
  }
  if (calibration) {
    neo_calibration(code);
    return;
  }
  if (system_page) {
    neo_system_page(system_page, code);
    return;
  }
  if (timer_page) {
    neo_timer_hold(code);
    return;
  }
  if (pin_page) {
    neo_pin(code);
    return;
  }
  if (installer) {
    neo_installer(code);
    return;
  }
  switch (code) {
  case 0x188:
  case 0x190:
    if ((snapshot.settings.flags & 256) && !snapshot.settings.default_level)
      neo_pin(0x201);
    else if (snapshot.runtime.mode > 1 && (snapshot.settings.flags & 64)) {
      neo_setpoint(0x201);
    } else if (snapshot.runtime.mode == 1 || snapshot.runtime.mode == 3 ||
               snapshot.runtime.mode == 4)
      navigate(&neo_display, &menu, code == 0x190 ? 3 : 4, 0, 0);
    else if (snapshot.runtime.mode > 1)
      neo_timer_hold(0x201);
    break;
  case 0x14a:
    if (snapshot.runtime.mode == 1)
      keys.repeat = 200;
    break;
  case 0x1ca:
    if (snapshot.runtime.mode == 1) {
      keys.armed = 0;
      if (snapshot.settings.flags & 256)
        neo_pin(0x201);
      else
        neo_calibration(0x201);
    }
    break;
  case 0x154:
  case 0x155:
  case 0x158:
    if (snapshot.runtime.mode == 1)
      keys.repeat = code == 0x154 ? 400 : code == 0x155 ? 60 : 100;
    break;
  case 0x1d4:
  case 0x1d5:
  case 0x1d8:
    if (snapshot.runtime.mode == 1) {
      keys.armed = 0;
      if (snapshot.settings.flags & 256)
        neo_pin(0x201);
      else
        neo_system_page(code == 0x1d8 ? 14 : 3, 0x201);
    }
    break;
  case 0x141:
  case 0x144:
    keys.repeat = snapshot.runtime.mode == 1 ? 100 : 20;
    break;
  case 0x142:
    if (snapshot.runtime.mode == 1 || menu.selected == 16 || menu.selected == 2)
      keys.repeat = 200;
    else if (menu.selected == 1)
      keys.repeat = 40;
    break;
  case 0x145:
    keys.repeat = 100;
    break;
  case 0x1c5:
    keys.armed = 0;
    alternate = 200;
    break;
  case 0x1c1:
  case 0x1c4:
    keys.repeat = 2; // fall through
  case 0x181:
  case 0x184:
    navigate(&neo_display, &menu, (code & 4) ? 1 : 2, 0, 0);
    break;
  case 0x182:
    if (snapshot.settings.flags & 256) {
      neo_pin(0x201);
      break;
    }
    if (menu.selected == 16) {
      neo_installer(0x201);
    } else if (menu.selected == 1) {
      if (snapshot.runtime.mode == 1)
        snapshot.settings.flags &= ~16u;
      else if (snapshot.runtime.mode >= 5)
        snapshot.settings.flags |= 2;
      else {
        snapshot.settings.flags &= ~14u;
        snapshot.settings.expires = 0;
      }
      dirty |= 0x10;
    } else if (menu.selected == 4 || menu.selected == 8 ||
               menu.selected == 32 ||
               (menu.selected == 2 &&
                (snapshot.settings.flags & 0x48) == 0x40)) {
      neo_editor_open(menu.selected);
    }
    break;
  case 0x1c2:
    keys.armed = 0;
    if ((snapshot.settings.flags & 256) || menu.selected == 2)
      neo_pin(0x201);
    else if (menu.selected == 16 && snapshot.runtime.mode == 1)
      neo_leave_requested = 1;
    else if (menu.selected == 1) {
      snapshot.settings.flags |= 16;
      menu.selected = 16;
      dirty |= 0x10;
    }
  }
}

static void wake(void) {
  for (int i = 0; i < 200; i++)
    GPIO_PBCLR = 1;
  for (int i = 0; i < 20; i++)
    GPIO_PBSET = 1;
}

// 0x080261b0, SC2 touch controller register 1.
static uint8_t sample(void) {
  wake();
  uint8_t value = 255;
  if (i2c)
    return neo_twi_read(0x10, 1, &value, 1) ? value : 255;
  SC2_MODE = SC2_MODE_DISABLED;
  GPIO_PACFGL = (GPIO_PACFGL & ~0xfffu) | 0x949;
  SC2_RATELIN = 5;
  SC2_RATEEXP = 1;
  SC2_SPICFG = SC_SPIMST;
  INT_SC2FLAG = 0;
  SC2_MODE = SC2_MODE_SPI;
  for (int i = 0; i < 200; i++)
    GPIO_PBCLR = 1;
  for (unsigned j = 0; j < 3; j++) {
    SC2_DATA = j ? 255 : 1;
    if (!neo_spi_idle()) {
      GPIO_PBSET = 1;
      return 255;
    }
    if (!j || (SC2_SPISTAT & SC_SPIRXVAL))
      value = SC2_DATA;
    else
      value = 255;
  }
  for (int i = 0; i < 2000; i++)
    GPIO_PBSET = 1;
  return value;
}

void neo_keys_init(void) {
  uint8_t version;
  wake();
  i2c = neo_twi_read(0x10, 2, &version, 1);
  keys.armed = 1;
}

void neo_keys_tick(void) {
  neo_editor_tick();
  if (!(++phase & 1)) {
    uint16_t events[4];
    unsigned count = neo_buttons(&keys, sample(), events);
    for (unsigned i = 0; i < count; i++)
      event(events[i]);
  }
  if (backlight && !--backlight)
    GPIO_PBCLR = 16;
  if (edit_timeout && !--edit_timeout) {
    if (calibration)
      neo_calibration(0x202);
    else if (neo_edit.channel)
      neo_setpoint(0x202);
    else if (timer_page)
      neo_timer_hold(0x202);
    else if (pin_page)
      neo_pin(0x202);
    else if (system_page)
      neo_system_page(system_page, 0x202);
    else if (installer)
      neo_installer(0x202);
  }
  if (alternate)
    alternate--;
}
void neo_repeat(unsigned ticks) { keys.repeat = ticks; }
