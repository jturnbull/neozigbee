// v35 clock display, date editor and hold countdown. All time values use
// seconds since 1 January 2000 except where a field or unit is named.
#include "display.h"

uint32_t calendar_split(uint32_t seconds, uint8_t *time, uint8_t *date, uint32_t r3);
uint32_t calendar_length(uint32_t month, uint32_t year);
uint32_t join_clock(const uint8_t *time, const uint8_t *date);
void ui_clear_time(Display *d, int clear_days);
void ui_number(Display *d, uint8_t value, unsigned slot, int pad, int hexadecimal);

enum Field { MINUTE = 2, HOUR = 4, DAY = 8, MONTH = 16, YEAR = 32 };

// 0x080244e4 and 0x0802452a. A field's lower bits select less
// significant components, which are set to their inclusive bounds.
uint32_t panel_boundary(uint32_t seconds, unsigned field, int upper) {
    uint8_t time[3], date[4];
    calendar_split(seconds, time, date, 0);
    unsigned mask = field - 1;
    if (mask & MONTH) date[1] = upper ? 12 : 1;
    if (mask & DAY) date[2] = upper ? calendar_length(date[1], date[0]) : 1;
    if (mask & HOUR) time[2] = upper ? 23 : 0;
    if (mask & MINUTE) time[1] = upper ? 59 : 0;
    if (mask & 1) time[0] = upper ? 59 : 0;
    return join_clock(time, date);
}

// 0x0801bcac. The two-digit hour field saturates at 99:59.
unsigned panel_remaining(uint32_t now, uint32_t until) {
    if (until <= now) return 0;
    uint32_t minutes = (until - now + 59u) / 60;
    return minutes < 6000 ? minutes : 5999;
}

static void pair(Display *d, unsigned left, unsigned right, int colon) {
    ui_number(d, left, 14, 1, 0);
    ui_number(d, right, 18, 1, 0);
    display_icon(d, 75, colon, 0);
}

// 0x08024584. Clock bytes at 0x20002ad6 are hour, minute, second,
// weekday, day of month, month and year since 1900.
void panel_clock(Display *d, unsigned mode, unsigned grouping, const uint8_t clock[7],
                 uint32_t now, uint32_t expires, uint32_t hold_until) {
    display_icon(d, 59, 0, 0);
    display_icon(d, 97, 0, 0);
    display_icon(d, 92, 0, 0);
    display_icon(d, 90, 0, 0);
    ui_clear_time(d, 1);
    if (grouping && mode != 2) display_days(d, clock[3], 0, 0, 0);
    switch (mode) {
    case 2: {
        uint8_t time[3], date[4];
        calendar_split(expires, time, date, 0);
        display_icon(d, 97, 1, 0);
        display_icon(d, 59, 1, 0);
        if (date[0] == clock[6] && date[1] == clock[5] && date[2] == clock[4]) {
            pair(d, time[2], time[1], 1);
        } else {
            display_icon(d, 67, 1, 0);
            display_icon(d, 83, 1, 0);
            pair(d, date[2], date[1], 0);
        }
        break;
    }
    case 5: {
        unsigned minutes = panel_remaining(now, hold_until);
        display_icon(d, 92, 1, 0);
        display_icon(d, 90, 1, 0);
        pair(d, minutes / 60, minutes % 60, !(clock[2] & 1));
        break;
    }
    case 3: case 4: case 6:
        if (grouping) pair(d, clock[0], clock[1], !(clock[2] & 1));
        break;
    }
}

static void blink(Display *d, unsigned slot) {
    display_digit(d, slot, 1, 1);
    display_digit(d, slot + 2, 1, 1);
}

// 0x080246b8. Blink only the selected field, including all four year digits.
void panel_edit(Display *d, uint32_t seconds, unsigned field) {
    uint8_t time[3], date[4];
    calendar_split(seconds, time, date, 0);
    ui_clear_time(d, 1);
    switch (field) {
    case HOUR: case MINUTE:
        display_icon(d, 88, 1, 0);
        display_days(d, date[3], 0, 0, 0);
        pair(d, time[2], time[1], 1);
        blink(d, field == HOUR ? 14 : 18);
        break;
    case DAY:
        display_icon(d, 67, 1, 0);
        display_days(d, date[3], 0, 0, 0);
        ui_number(d, date[2], 14, 1, 0);
        blink(d, 14);
        break;
    case MONTH:
        display_icon(d, 83, 1, 0);
        ui_number(d, date[1], 18, 1, 0);
        blink(d, 18);
        break;
    case YEAR: {
        unsigned year = 1900 + date[0];
        display_icon(d, 89, 1, 0);
        pair(d, year / 100, year % 100, 0);
        blink(d, 14);
        blink(d, 18);
        break;
    }
    }
}
