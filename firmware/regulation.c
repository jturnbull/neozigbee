// Thermostat branch of 0x0801d604. The caller supplies valid selector and
// equipment indexes, positive differential, sensor results and schedule targets.
#include "regulation.h"
#include "temperature_units.h"

// 0x0801d660. The assertion path for equal thresholds is excluded.
int hysteresis(int reading, int on, int off, int active) {
    if (on < off) return active ? reading < off : reading <= on;
    return active ? reading > off : reading >= on;
}

// 0x0801d698. Only the return value is modelled. There are no RAM writes.
int demand_level(int gap, int threshold, int previous, int fahrenheit) {
    if (gap < 0) return 0;
    if (gap < threshold) return previous ? 10 : 0;
    int step = fahrenheit ? 100 : 90;
    int excess = (int16_t)(gap - threshold);
    if (excess > 4 * step) excess = 4 * step;
    int result = (uint8_t)(10 + excess * 89 / 3 / step);
    return result > 99 ? 99 : result;
}

// 0x0801ca04. The masks are the third byte in each sensor table row.
int probe_fault(const Regulation *r) {
    static const uint8_t masks[] = {1, 4, 8, 9, 12};
    return masks[r->selector] & r->faults;
}

static int needs_preheat(Control *c, Regulation *r, int step) {
    if (c->mode != 6 || !r->hours || r->deadline == UINT32_MAX) return 0;
    if (!hysteresis(r->cached, (int16_t)(c->target - step), c->target, c->flags & 3))
        return 0;
    uint32_t remaining = r->deadline - c->wall;
    if (remaining > r->hours * 3600u) return 0;
    if (c->flags & 1) return 1;
    int32_t projected = (int32_t)((uint32_t)c->estimate * (c->target - r->live));
    return remaining < (uint32_t)(projected / 90);
}

static void start_preheat(Control *c, Regulation *r) {
    if (!c->state) {
        c->initial = r->live;
        c->since = c->now;
        if (r->preheat_start != c->wall) {
            r->preheat_start = c->wall;
            c->dirty |= 0x10;
        }
        c->state = 1;
    } else if (c->state == 2) {
        c->state = 3;
    } else return;
    raise_control(c, 1);
}

// 0x0801d6ec. Additional stage calculations with discarded results are
// omitted. This models changes to RAM, not the final clock read in R0.
void regulate(Control *c, Regulation *r) {
    int fahrenheit = c->settings & 32;
    int step = scale(fahrenheit);
    int limited = r->selector >= 2 &&
        (r->secondary == MISSING || hysteresis(r->secondary, r->limit,
            (int16_t)(r->limit - (fahrenheit ? 100 : 90)), c->flags & 32));
    int heat = 0, boost = 0, cool = 0, preheat = 0;
    if (r->cached != MISSING && c->mode > 1) {
        if (r->operation == 1 || r->operation == 3) {
            preheat = needs_preheat(c, r, step);
            int16_t threshold = r->heat - r->differential;
            heat = r->heat != MISSING &&
                hysteresis(r->cached, threshold, r->heat, c->flags & 2);
            int suppressed = (c->flags & 0x1100) == 0x1100 &&
                             (c->settings & 0x40400) == 0x40400;
            boost = heat && r->equipment == 5 && !suppressed &&
                hysteresis(r->cached, (int16_t)(threshold - step), threshold,
                           c->flags & 0x10000);
        }
        if ((c->settings & 128) && (r->operation == 2 || r->operation == 3))
            cool = r->cool != MISSING && hysteresis(r->cached,
                (int16_t)(r->cool + r->differential), r->cool, c->flags & 4);
    }
    int delayed = !(c->flags & 8) && c->now - c->stopped <= r->delay * 60u;
    lower_control(c, 16);
    if (limited) raise_control(c, 32);
    else lower_control(c, 32);
    if (probe_fault(r) || r->cached == MISSING) {
        lower_control(c, 0x30007);
        stop_preheat(c, MISSING);
    } else if (cool) {
        if (!delayed) raise_control(c, 4);
        stop_preheat(c, r->live);
        lower_control(c, 0x10002);
    } else if (heat) {
        if (delayed) lower_control(c, 0x10002);
        else {
            raise_control(c, 2);
            if (boost) raise_control(c, 0x10000);
            else lower_control(c, 0x10000);
        }
        stop_preheat(c, r->live);
        lower_control(c, 0x20004);
    } else {
        lower_control(c, 0x30006);
        if (!preheat) stop_preheat(c, r->live);
        else if (!delayed) start_preheat(c, r);
    }
    if (!(c->flags & (limited ? 4 : 0x17))) lower_control(c, 8);
    else if (!delayed) raise_control(c, 8);
}
