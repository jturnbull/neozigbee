/* Offline neoStat v35 programme codec. Six records are always transferred,
 * including unused periods. Inputs and outputs must not overlap. */
#include "programme.h"

_Static_assert(sizeof(Period) == 4, "Expected four-byte ARM layout");

#include "temperature_units.h"

/* 0x0801be44. The caller supplies a valid record index from 0 to 6. */
void encode_programme(const Period week[7][6], uint32_t day, uint32_t flags,
                      uint8_t wire[18]) {
    for (unsigned i = 0; i < 6; ++i) {
        const Period *p = &week[day][i];
        wire[3*i] = p->hour;
        wire[3*i+1] = p->minute;
        wire[3*i+2] = pack_half(p->temperature, !!(flags & 32));
    }
}

/* 0x0801be84 through its conversion loop, before change detection.
 * Hours above 24 become disabled. Invalid minutes become zero. */
void decode_programme(const uint8_t wire[18], uint32_t flags, Period row[6]) {
    for (unsigned i = 0; i < 6; ++i) {
        uint8_t hour = wire[3*i], minute = wire[3*i+1];
        row[i].hour = hour > 24 ? 24 : hour;
        row[i].minute = minute > 59 ? 0 : minute;
        row[i].temperature = unpack_half(wire[3*i+2], !!(flags & 32), 0);
    }
}

// Offline RAM update for 0x0801bd52 and 0x0801bdc8. No peripheral or flash I/O.
int update_row(ChangeState *state, unsigned day, const uint8_t *input, int timer) {
    if (day > 7) return 0;
    unsigned index = day % 7;
    unsigned size = timer ? 16 : 24;
    uint8_t *row = state->week + size * index;
    unsigned i = 0;
    while (i < size && row[i] == input[i]) ++i;
    if (i == size) return 0;
    for (; i < size; ++i) row[i] = input[i];
    unsigned block = (timer ? 0x106 : 0x102) + index / 2;
    for (i = 0; i < 11; ++i) {
        if (state->reports[i].block == block) {
            state->reports[i].pending = 1;
            break;
        }
    }
    *state->dirty |= 1u << ((timer ? 16 : 24) + index);
    return 1;
}

// Normal schedule selection within 0x0801d39a. Sunday starts the week.
// Time distances are minutes, relative to the current minute of the week.
enum { DAY = 1440, WEEK = 7 * DAY };
static unsigned schedule_row(unsigned mode, unsigned day) {
    if (mode == 3) return 0;
    if (mode == 2) return day;
    return day > 0 && day < 6;
}

void heating_week(const Period week[7][6], int mode, int slots, int now,
                  Selection *s) {
    *s = (Selection){0, 0, WEEK + 1, WEEK + 1, 3490, 3490};
    if (!mode) return;
    for (int day = 0; day < 7; ++day) {
        int row = schedule_row(mode, day);
        for (int i = 0; i < slots; ++i) {
            const Period *p = &week[row][i];
            if (p->hour >= 24) continue;
            int start = day * DAY + p->hour * 60 + p->minute;
            int past = (now + WEEK - start) % WEEK;
            int future = WEEK - past;
            if (past < s->elapsed) {
                s->row = row;
                s->period = i + 1;
                s->current = p->temperature;
                s->elapsed = past;
            }
            if (future < s->remaining) {
                s->next = p->temperature;
                s->remaining = future;
            }
        }
    }
}

void timer_week(const Interval week[7][4], int mode, int now, Selection *s) {
    *s = (Selection){0, 0, WEEK + 1, WEEK + 1, 0, 0};
    if (!mode) return;
    for (int day = 0; day < 7; ++day) {
        int row = schedule_row(mode, day);
        for (int i = 0; i < 4; ++i) {
            const Interval *p = &week[row][i];
            if (p->start_hour >= 24 || p->end_hour >= 24) continue;
            int start = day * DAY + p->start_hour * 60 + p->start_min;
            int end = day * DAY + p->end_hour * 60 + p->end_min;
            if (end <= start) end += DAY;
            int age = (now + WEEK - start) % WEEK;
            if (age < end - start) {
                *s = (Selection){row, i + 1, age, end - start - age, 1, 0};
                break;
            }
            if (!s->current) {
                int past = (now + WEEK - end) % WEEK;
                int future = (start + WEEK - now) % WEEK;
                if (past < s->elapsed) s->elapsed = past;
                if (future < s->remaining) s->remaining = future;
            }
        }
    }
}
