#ifndef PROGRAMME_V35_H
#define PROGRAMME_V35_H

#include <stdint.h>

typedef struct {
    uint8_t hour, minute;
    int16_t temperature;
} Period;

typedef struct {
    int row, period, elapsed, remaining, current, next;
} Selection;

typedef struct {
    uint8_t start_hour, start_min, end_hour, end_min;
} Interval;

void heating_week(const Period week[7][6], int mode, int slots, int now,
                  Selection *s);
void timer_week(const Interval week[7][4], int mode, int now, Selection *s);

typedef struct {
    uint16_t block;
    uint8_t pending, delay;
} Report;

typedef struct {
    uint8_t *week;
    uint32_t *dirty;
    Report *reports;
} ChangeState;

int update_row(ChangeState *, unsigned, const uint8_t *, int);
void encode_programme(const Period [7][6], uint32_t, uint32_t, uint8_t [18]);
void decode_programme(const uint8_t [18], uint32_t, Period [6]);
#endif
