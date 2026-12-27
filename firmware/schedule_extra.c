/* Offline reconstruction of schedule state, hold expiry and target selection.
 * These layouts are relative to 0x200023dc and 0x20002a90 respectively. */
#include <stddef.h>
#include "schedule_extra.h"
#include "control.h"

_Static_assert(offsetof(Settings, heating) == 0x82, "Heating offset");
_Static_assert(offsetof(Settings, timers) == 0x12a, "Timer offset");
_Static_assert(offsetof(Runtime, day) == 0x49, "Clock offset");

// 0x0801d10c. Both deadlines are exclusive.
uint8_t schedule_mode(const Settings *s, uint32_t now) {
    if (s->flags & 16) return 1;
    if ((s->flags & 1) && now < s->hold_until) return 5;
    if ((s->flags & 8) && now < s->expires) return 2;
    if (s->flags & 4) return 3;
    if (s->flags & 2) return 4;
    return 6;
}

// 0x0801d150. Only a transition from a known mode resets overrides.
void update_mode(Settings *s, Runtime *r, uint32_t *dirty, uint32_t now) {
    unsigned old = r->mode;
    r->mode = schedule_mode(s, now);
    if (old == r->mode) return;
    *dirty |= 0x40;
    if (!old) return;
    unsigned clear = 0;
    if (r->mode == 5) clear = 0x120000;
    if (r->mode == 6 && r->next_time != UINT32_MAX) clear = 0x90000;
    if (s->flags & clear) {
        s->flags &= ~clear;
        *dirty |= 0x10;
    }
    if (r->mode >= 2 && r->mode <= 4 && (old < 2 || old > 4)
        && s->level != s->default_level) {
        s->level = s->default_level;
        *dirty |= 0x10;
    }
}

// 0x0801b878, 0x0801b896 and 0x0801b98e
int primary_target(const Settings *s, const Runtime *r) {
    switch (r->mode) {
    case 2: case 3: case 4: return s->level;
    case 5: return (s->flags & 0x20000) ? s->hold_override : s->hold;
    case 6:
        if ((s->flags & 0x10000) && s->override_time >= r->previous_time
            && s->override_time < r->next_time) return s->override;
        return r->current;
    default: return INT16_MAX;
    }
}

int secondary_target(const Settings *s, const Runtime *r) {
    if (r->mode == 5)
        return (s->flags & 0x100000) ? s->second_hold_override : s->second_hold;
    if (r->mode == 6)
        return (s->flags & 0x80000) ? s->second_override : r->second;
    return INT16_MAX;
}

int timer_active(const Settings *s, const Runtime *r) {
    return timer_demand_for_mode(r->mode, s->flags, r->active);
}

// 0x0801d39a. The default lookup is supplied as 3490 by the weekly model.
// Sensor sampling and learning on preheat completion are separate operations.
int update_schedule(const Settings *s, Runtime *r, uint32_t *dirty, uint32_t now) {
    Selection selected;
    int minute = (r->day % 7 * 24 + r->hour) * 60 + r->minute;
    int heat = s->flags & 64;
    if (heat)
        heating_week(s->heating, s->grouping, (s->flags & 4096) ? 6 : 4, minute, &selected);
    else
        timer_week(s->timers, s->grouping, minute, &selected);

    uint8_t *row = heat ? &r->heat_row : &r->timer_row;
    uint8_t *slot = heat ? &r->heat_slot : &r->timer_slot;
    if (*row != selected.row || *slot != selected.period) {
        *row = selected.row;
        *slot = selected.period;
        *dirty |= 0x40;
    }
    uint32_t previous = 0, next = UINT32_MAX;
    uint32_t minutes = now / 60;
    if (selected.elapsed <= 10080 && (unsigned)selected.elapsed < minutes)
        previous = (minutes - selected.elapsed) * 60;
    if (selected.remaining <= 10080)
        next = (minutes + selected.remaining) * 60;
    if (previous == r->previous_time && next == r->next_time &&
        (heat ? (r->current == selected.current && r->next == selected.next)
              : r->active == selected.current))
        return 0;
    r->previous_time = previous;
    r->next_time = next;
    if (heat) {
        if (r->preheat == 1 || r->preheat == 3) r->flags &= ~1u;
        r->preheat = 0;
        r->current = selected.current;
        r->next = selected.next;
        r->second = s->second_level;
    } else {
        r->active = selected.current;
    }
    *dirty |= 0x40;
    return 1;
}
