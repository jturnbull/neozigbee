#include PLATFORM_HEADER
#include "stack/include/ember.h"
#include "hal/hal.h"
#include "app/util/serial/serial.h"
#include "application.h"
#include "ota_client.h"
#include "peripherals.h"
#include "lcd.h"
#include "screen.h"
#include "editor.h"
#include "join.h"
#include "defaults.h"
#include "filesystem.h"
#include "flash.h"
#include "thermistor.h"
#include "regulation.h"
#include "sensors.h"
#include "temperature_units.h"

uint32_t calendar_split(uint32_t, uint8_t *, uint8_t *, uint32_t);
void update_mode(Settings *, Runtime *, uint32_t *, uint32_t);
int update_schedule(const Settings *, Runtime *, uint32_t *, uint32_t);
void timer_control(Control *);
int live_reading(Sensors *);

// Model the separate v35 settings, runtime and sample records without
// relying on the original IAR placement of globals.
static Control control;
Sensors sensors;
uint32_t dirty;
NeoFiles neo_files;
volatile uint8_t neo_saved;
NeoConfig neo_config;
static unsigned writable;
uint8_t neo_radio_failed;

// Keep relative state only when the clock survived. A bus error alone
// must not discard saved settings or turn a deadline into a new hold.
static void accept_clock(void) {
  if (!neo_clock_valid) return;
  snapshot.wall = neo_wall;
  if (!neo_clock_reset) return;
  neo_clock_reset = 0;
  Settings *s = &snapshot.settings;
  s->flags &= ~(0x2000u | 1u | 8u | 0x120000u | 0x90000u);
  s->hold_until = s->expires = s->override_time = 0;
  uint8_t *cfg = (uint8_t *)s;
  for (unsigned i = 80; i < 88; i += 2) {
    cfg[i] = 255;
    cfg[i + 1] = 127;
  }
  cfg[88] = cfg[89] = 255;
  dirty |= 0x10;
}

void neo_restore(void) {
  unsigned valid = neo_load(&neo_files, &neo_config);
  // Never overwrite unreadable records with defaults after an I/O failure.
  writable = valid | neo_absent_records;
  if (!(valid & NEO_SETTINGS))
    neo_defaults(&neo_config.settings);
  if (!(valid & NEO_SYSTEM)) {
    neo_config.system[4] = 10;
    neo_config.system[5] = 1;
  }
  halCommonMemCopy(&snapshot.settings, &neo_config.settings, sizeof(Settings));
  uint8_t *cfg = (uint8_t *)&snapshot.settings;
  if ((valid & NEO_SETTINGS) && cfg[6] != 1) {
    if (!cfg[6])
      for (unsigned i = 122; i < 130; i += 2) {
        cfg[i] = 255;
        cfg[i + 1] = 127;
      }
    cfg[6] = 1;
    dirty |= 0x10;
  }
  accept_clock();
}

void neo_commit(uint32_t changes) {
  unsigned mask = (changes & 0x400) ? NEO_SYSTEM : 0;
  if (changes & (0x7f7f0000u | 0x30)) {
    mask |= NEO_SETTINGS;
    halCommonMemCopy(&neo_config.settings, &snapshot.settings,
                     sizeof(Settings));
  }
  mask &= writable;
  if (!mask)
    return;
  neo_save(&neo_files, &neo_config, mask);
  neo_saved = neo_write_files(&neo_files, mask, neo_flash_read,
                              neo_flash_program, neo_flash_erase);
  // A failed retirement may leave two heads. Mount must resolve them
  // before another write to the affected file.
  writable &= ~(mask & ~neo_saved);
}

int calibrated(Sensors *, unsigned);
int round_display(int, int, int);
#define COPY_FIELD(dst, src) halCommonMemCopy(&(dst), (src), sizeof(dst))
#define WRITE_FIELD(dst, src) halCommonMemCopy((dst), &(src), sizeof(src))

// v35 0x0801cacc, 0x0801cb80. Apply the auxiliary probe correction
// once per completed scan, before publishing calibrated temperatures.
void neo_sample_step(void) {
  uint8_t *run = (uint8_t *)&snapshot.runtime;
  uint8_t *cfg = (uint8_t *)&snapshot.settings;
  sensors.unit = !!(cfg[0] & 32);
  sensors.correction_mode = neo_config.system[5];
  neo_temperatures(sensors.raw, neo_adc, sensors.unit, neo_config.system[4]);
  COPY_FIELD(sensors.correction, run + 30);
  WRITE_FIELD(run + 32, sensors.correction);
  int16_t previous = sensors.correction;
  int16_t diff = (int16_t)(sensors.raw[1] - sensors.raw[0]);
  if (sensors.raw[0] == MISSING || sensors.raw[1] == MISSING)
    sensors.correction = MISSING;
  else {
    int next = diff < 0 ? 0 : diff > 2047 ? 0x7ff0 : diff * 16;
    int delta = next - previous;
    if (previous != MISSING)
      next = previous +
             (delta > 100 || delta < -100 ? delta / 100 : (delta > 0 ? 1 : -1));
    sensors.correction = next;
  }
  WRITE_FIELD(run + 30, sensors.correction);
  COPY_FIELD(sensors.offset, cfg + 122);
  COPY_FIELD(sensors.stored, run + 34);
  run[48] = 0;
  for (unsigned i = 0; i < 4; i++) {
    if (sensors.raw[i] == MISSING)
      run[48] |= 1u << i;
    int v = calibrated(&sensors, i);
    if (v != MISSING)
      v = round_display(v, sensors.unit, 1);
    if (sensors.stored[i] != v)
      dirty |= 0x40;
    sensors.stored[i] = v;
  }
  WRITE_FIELD(run + 34, sensors.stored);
}

void roll_extremes(Control *);
void record_extremes(Control *, int);
void clear_peak(Control *);
uint32_t calendar_weekday(uint32_t);

// v35 0x0801bf9c and 0x0801c298. Expire rates outside the previous week.
static void history_step(Control *c, uint8_t *cfg, int reading) {
  COPY_FIELD(c->low, cfg + 80);
  COPY_FIELD(c->high, cfg + 82);
  COPY_FIELD(c->previous_low, cfg + 84);
  COPY_FIELD(c->previous_high, cfg + 86);
  COPY_FIELD(c->day, cfg + 88);
  roll_extremes(c);
  if (reading != MISSING) record_extremes(c, reading);
  WRITE_FIELD(cfg + 80, c->low);
  WRITE_FIELD(cfg + 82, c->high);
  WRITE_FIELD(cfg + 84, c->previous_low);
  WRITE_FIELD(cfg + 86, c->previous_high);
  WRITE_FIELD(cfg + 88, c->day);
  if (c->peak_day != c->day) {
    if (c->peak_day < c->day && c->day - c->peak_day <= 7)
      c->history[calendar_weekday(c->peak_day) % 7] =
          (DailyRate){c->peak_day, c->peak};
    clear_peak(c);
  }
  for (unsigned i = 0; i < 7; i++) {
    DailyRate *h = c->history + i;
    if (h->rate && (h->day >= c->day || c->day - h->day > 7)) {
      *h = (DailyRate){UINT16_MAX, 0};
      c->pending = 1;
    }
  }
}

void neo_control_step(void) {
  Settings *s = &snapshot.settings;
  Runtime *r = &snapshot.runtime;
  uint8_t *cfg = (uint8_t *)s, *run = (uint8_t *)r;
  uint8_t time[3], date[4];
  calendar_split(snapshot.wall, time, date, 0);
  r->hour = time[2];
  r->minute = time[1];
  r->second_of_minute = time[0];
  r->day = date[3];
  run[74] = date[2];
  run[75] = date[1];
  if (((s->flags & 1) || s->hold_until) &&
      (snapshot.wall >= s->hold_until || s->hold_until - snapshot.wall > 5999u * 60)) {
    s->hold_until = 0;
    s->flags &= ~(1u | 0x120000u);
    dirty |= 0x10;
  }
  if ((s->flags & 8) && snapshot.wall >= s->expires) {
    s->flags &= ~8u;
    s->expires = 0;
    dirty |= 0x10;
  }
  neo_route(&snapshot);
  update_mode(s, r, &dirty, snapshot.wall);
  // Span limits are relative to the current period. Select it before
  // normalisation and re-evaluate only if that changed a programme row.
  update_schedule(s, r, &dirty, snapshot.wall);
  if (dirty & 0x7f7f0010u || !snapshot.uptime) {
    neo_normalise(&snapshot);
    if (dirty & 0x7f000000u)
      update_schedule(s, r, &dirty, snapshot.wall);
  }
  if ((s->flags & 0x90000) && (s->override_time < r->previous_time ||
                                s->override_time >= r->next_time)) {
    s->flags &= ~0x90000u;
    dirty |= 0x10;
  }
  Control *c = &control;
  c->wall = snapshot.wall;
  c->now = snapshot.uptime;
  c->flags = r->flags;
  c->mode = r->mode;
  c->settings = s->flags;
  c->timer = r->active;
  c->dirty = dirty;
  COPY_FIELD(c->stopped, run + 52);
  COPY_FIELD(c->started, run + 56);
  int cached = MISSING;
  if (!(s->flags & 64))
    timer_control(c);
  else if (cfg[5] < 5) {
    Regulation reg = {.deadline = r->next_time,
                      .selector = cfg[5],
                      .faults = run[48],
                      .operation = cfg[7],
                      .equipment = cfg[119],
                      .hours = cfg[38],
                      .delay = cfg[39],
                      .heat = primary_target(s, r),
                      .cool = secondary_target(s, r)};
    COPY_FIELD(reg.differential, cfg + 34);
    COPY_FIELD(reg.limit, cfg + 36);
    COPY_FIELD(reg.preheat_start, cfg + 76);
    COPY_FIELD(c->target, run + 18);
    COPY_FIELD(c->estimate, cfg + 40);
    COPY_FIELD(c->peak, cfg + 42);
    COPY_FIELD(c->peak_day, cfg + 44);
    COPY_FIELD(c->history, cfg + 46);

    COPY_FIELD(c->initial, run + 60);
    COPY_FIELD(c->since, run + 64);
    c->state = r->preheat;
    sensors.selector = cfg[5];
    sensors.combination = cfg[96];
    sensors.unit = !!(s->flags & 32);
    sensors.flags = r->flags;
    sensors.now = snapshot.uptime;
    COPY_FIELD(sensors.correction, run + 30);
    COPY_FIELD(sensors.offset, cfg + 122);
    COPY_FIELD(sensors.stored, run + 34);
    COPY_FIELD(sensors.hub, run + 42);
    COPY_FIELD(sensors.stamp, run + 44);
    cached = reg.cached = cached_reading(&sensors);
    reg.live = live_reading(&sensors);
    reg.secondary = secondary(&sensors);
    WRITE_FIELD(run + 42, sensors.hub);
    WRITE_FIELD(run + 44, sensors.stamp);
    history_step(c, cfg, probe_fault(&reg) ? MISSING : reg.live);
    if (reg.differential > 0 && reg.differential != MISSING)
      regulate(c, &reg);
    else
      lower_control(c, 0x3001f);
    if (c->pending) {
      c->dirty |= 0x20;
      c->pending = 0;
    }
    WRITE_FIELD(cfg + 76, reg.preheat_start);
    WRITE_FIELD(cfg + 40, c->estimate);
    WRITE_FIELD(cfg + 42, c->peak);
    WRITE_FIELD(cfg + 44, c->peak_day);
    WRITE_FIELD(cfg + 46, c->history);
    WRITE_FIELD(run + 60, c->initial);
    WRITE_FIELD(run + 64, c->since);
    r->preheat = c->state;
  } else {
    lower_control(c, 0x3001f);
  }
  r->flags = c->flags;
  WRITE_FIELD(run + 52, c->stopped);
  WRITE_FIELD(run + 56, c->started);
  if (c->dirty & 0x70) {
    mark_report(0x101);
    mark_report(0x10a);
  }
  if (c->dirty & 0x10)
    neo_editor_event(0x1003);
  if (c->dirty & 0x7f7f0000u)
    neo_editor_event(0x1005);
  neo_screen(&neo_display, &snapshot, cached, date[0]);
  neo_commit(c->dirty);
  dirty = 0;
}

void neo_main(void) {
  halInit();
  INTERRUPTS_ON();
  EmberStatus status = emberInit();
  emberSerialInit(1, BAUD_115200, PARITY_NONE, 1);
  neo_radio_failed = status != EMBER_SUCCESS;
  neo_peripherals_init();
  halCommonMemSet(&neo_files, 0xff, sizeof neo_files);
  if (neo_flash_init() &&
      neo_recover(neo_flash_read, neo_flash_program, neo_flash_erase))
    neo_read_files(&neo_files, neo_flash_read);
  neo_restore();
  neo_lcd_init();
  neo_keys_init();
  uint32_t batches = 0;
  uint8_t *run = (uint8_t *)&snapshot.runtime;
  int16_t missing = MISSING;
  for (unsigned i = 30; i <= 42; i += 2)
    WRITE_FIELD(run + i, missing);
  for (unsigned i = 0; i < 4; i++)
    sensors.raw[i] = MISSING;
  run[48] = 0;
  if (neo_clock_valid)
    neo_control_step();
  else
    neo_clock_fault();
  neo_lcd_service();
  if (!neo_radio_failed) {
    neo_network_restore();
    emberSetManufacturerCode(0x1002);
    emberSetMaximumIncomingTransferSize(0x52);
    emberSetMaximumOutgoingTransferSize(0x52);
  }
  uint32_t last_sample = 0, last_advance = 0;
  uint16_t last = halCommonGetInt16uMillisecondTick(), second = last;
  for (;;) {
    halResetWatchdog();
    if (!neo_radio_failed) {
      emberTick();
      neo_join_service();
      neo_ota_service();
    }
    neo_peripherals_service();
    if (neo_adc_batches != batches) {
      batches = neo_adc_batches;
      last_sample = snapshot.uptime;
      neo_sample_step();
    }
    uint16_t now = halCommonGetInt16uMillisecondTick();
    if ((uint16_t)(now - last) < 25)
      continue;
    last = now;
    neo_contact_tick();
    neo_keys_tick();
    neo_lcd_service();
    unsigned model = ((uint8_t *)&snapshot.settings)[119];
    neo_relays(neo_clock_valid ? relay_mask(snapshot.runtime.flags, model) : 0);
    if ((uint16_t)(now - second) >= 1024) {
      second += 1024;
      snapshot.uptime++;
      neo_ota_tick();
      // A batch takes 400 conversions at 25 ticks each. Never keep
      // regulating against an old reading after two missed batches.
      if (snapshot.uptime - last_sample >= 20 && run[48] != 15) {
        run[48] = 15;
        for (unsigned i = 0; i < 4; i++) {
          sensors.raw[i] = MISSING;
          WRITE_FIELD(run + 34 + 2 * i, missing);
        }
        dirty |= 0x40;
      }
      neo_refresh_clock();
      // A stopped oscillator can keep returning a plausible calendar.
      if (neo_clock_valid) {
        if (neo_wall != snapshot.wall)
          last_advance = snapshot.uptime;
        else if (snapshot.uptime - last_advance >= 3)
          neo_clock_valid = 0;
      }
      if (neo_clock_valid) {
        accept_clock();
        neo_control_step();
      } else {
        snapshot.runtime.flags &= ~0x3001fu;
        neo_relays(0);
        neo_clock_fault();
      }
      if (!neo_radio_failed) report_tick();
    }
  }
}
