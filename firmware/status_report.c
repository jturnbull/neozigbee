// Complete readouts from the two status branches of 0x080251ee.
// Settings span 0x1a4 bytes from 0x200023dc. Runtime spans 0x4c bytes
// from 0x20002a90. The clocks are wall seconds and uptime respectively.
#include "schedule_extra.h"
#include "sensors.h"
#include "temperature_units.h"

uint32_t calendar_weekday(uint32_t days);
unsigned panel_remaining(uint32_t now, uint32_t until);

static int16_t reading(const uint8_t *src) {
    return (int16_t)(src[0] | src[1] << 8);
}

static uint32_t word(const uint8_t *src) {
    return src[0] | src[1] << 8 | src[2] << 16 | (uint32_t)src[3] << 24;
}

static void put_word(uint8_t *out, uint32_t value) {
    for (unsigned i = 0; i < 4; i++) out[i] = value >> (8*i);
}

static void split_reading(uint8_t *out, int value, int unit) {
    int tenths = to_tenths(value, unit, 0);
    out[0] = tenths == MISSING ? 255 : tenths / 10;
    out[1] = tenths == MISSING ? 255 : tenths % 10;
}

static void time_pair(uint8_t *out, uint32_t seconds) {
    out[0] = seconds / 3600 % 24;
    out[1] = seconds / 60 % 60;
}

// 0x0801bbd0. The second countdown saturates at 731 days minus one minute.
static unsigned countdown(uint32_t now, uint32_t until) {
    if (until <= now) return 0;
    uint32_t minutes = (until - now + 59u) / 60;
    return minutes < 0x100fe0 ? minutes : 0x100fdf;
}

// 0x08024952, full 0x10a payload. The caller supplies the byte at 0x20002f67.
static void settings_payload(uint8_t *p, const uint8_t *s, const Runtime *r,
                             uint32_t now, uint8_t channel) {
    int unit = !!(s[0] & 32);
    p[0] = r->hour;
    p[1] = r->minute;
    p[2] = r->day % 7;
    p[3] = to_tenths(reading(s+0x22), unit, 1) / 10;
    p[4] = pack_half(reading(s+0x10), unit);
    p[5] = s[0x27];
    p[6] = to_tenths(reading(s+0x20), unit, 1) / 10;
    p[7] = pack_half(reading(s+0x24), unit);
    p[8] = s[0x26];
    p[9] = pack_half(reading(s+0x5a), unit);
    p[10] = to_tenths(reading(s+0x78), unit, 1) / 10;
    p[15] = (uint16_t)reading(s+0x28) / 60;
    p[24] = channel;
    put_word(p+26, word(s+0x19c));
    put_word(p+30, word(s+0x1a0));
    put_word(p+50, word(s+8));
    put_word(p+54, now);
    p[58] = s[0x77];
}

// 0x08024da8, full 0x101 payload. A sensor read can expire the cached
// hub sample, so this report can also update runtime RAM.
static void status_payload(uint8_t *p, const Settings *cfg, Runtime *r,
                           uint32_t now, uint32_t uptime) {
    const uint8_t *s = (const uint8_t *)cfg;
    uint8_t *run = (uint8_t *)r;
    uint32_t f = cfg->flags, g = r->flags;
    int unit = !!(f & 32), heating = !!(f & 64);
    int target = primary_target(cfg, r);
    unsigned hold = now ? panel_remaining(now, cfg->hold_until) : 0;
    unsigned left = now ? countdown(now, cfg->expires) : 0;
    Sensors sensors = {
        .selector = s[5], .combination = s[0x60], .flags = g, .now = uptime,
        .hub = reading(run+42), .stamp = word(run+44)
    };
    for (int i = 0; i < 4; ++i) sensors.stored[i] = reading(run+34+2*i);
    int measured = cached_reading(&sensors);
    run[42] = sensors.hub;
    run[43] = (uint16_t)sensors.hub >> 8;
    put_word(run+44, sensors.stamp);

    p[0] = NEO_REVISION;
    p[1] = ((f >> 1) & 1) | (f & 12) | ((f >> 1) & 16)
           | (((g & 10) == 10) << 5) | (((g & 12) == 12) << 6) | ((g & 16) << 3);
    p[2] = ((f >> 8) & 5) | (((g & 9) == 9) << 1)
           | ((g >> 2) & 8) | ((g >> 4) & 16) | (hold && (f & 1) ? 128 : 0);
    p[5] = ((f >> 4) & 1) | ((f >> 10) & 2);
    if (r->mode == 5 || (r->mode == 6 && heating && target != r->current)) p[5] |= 8;
    p[6] = heating | ((f >> 10) & 4);
    if (cfg->grouping == 3) p[6] |= 32;
    if (cfg->grouping == 1) p[6] |= 64;
    if (cfg->grouping == 2) p[6] |= 128;
    p[7] = hold / 60;
    p[8] = hold % 60;
    p[9] = heating ? pack_half(cfg->hold, unit) : (f >> 9) & 1;
    p[10] = left / 1440;
    split_reading(p+11, measured, unit);
    split_reading(p+13, target, unit);
    p[15] = pack_half(secondary_target(cfg, r), unit);

    p[19] = p[20] = p[21] = 255;
    if (r->mode == 2 || r->mode == 5 || (r->mode == 6 && r->next_time != UINT32_MAX)) {
        uint32_t change = r->mode == 2 ? cfg->expires :
                          r->mode == 5 ? cfg->hold_until : r->next_time;
        p[19] = calendar_weekday(change / 86400);
        time_pair(p+20, change);
    }
    p[22] = s[0x4a];
    p[23] = s[0x4b];
    p[24] = run[0x45];
    p[25] = s[0x27];
    p[28] = pack_half(secondary(&sensors), unit);
    p[29] = p[30] = 255;
    uint32_t stamp = word(s+0x4c);
    if (stamp && stamp < now && now - stamp < 86400) time_pair(p+29, word(run+0x40));
    split_reading(p+31, reading(s+0x54), unit);
    split_reading(p+33, reading(s+0x56), unit);
    p[35] = s[0x60] | s[5];
    p[36] = 12;
    p[37] = (s[7] & 3) | ((f >> 5) & 4) | ((f >> 7) & 8)
            | ((~f >> 11) & 16) | ((f >> 13) & 32) | (run[5] << 6);
    p[43] = 128 + 10*s[0x5f];
    p[45] = s[heating ? 0x5d : 0x5e];
    p[46] = heating ? r->heat_slot : r->timer_slot;
    p[47] = run[0x31];
    p[48] = left / 60 % 24;
    p[49] = left % 60;
    if (heating) p[53] = pack_half(cfg->second_hold, unit);
}

int status_report(unsigned block, uint8_t *out, const Settings *cfg, Runtime *r,
                  uint32_t now, uint32_t uptime, uint8_t channel) {
    if (block != 0x101 && block != 0x10a) return 0x86;
    out[0] = block == 0x101 ? 54 : 59;
    for (unsigned i = 1; i <= out[0]; i++) out[i] = 0;
    if (block == 0x101) status_payload(out+1, cfg, r, now, uptime);
    else settings_payload(out+1, (const uint8_t *)cfg, r, now, channel);
    return 0;
}
