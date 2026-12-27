// Offline reconstruction for the EM357 calendar routines in neoStat v35.
#include <stdint.h>

// The epoch, 1 January 2000, is Saturday. Monday has index one.
static inline uint32_t weekday(uint32_t days) {
    return (days + 5u) % 7u + 1u;
}

// 0x08020da8
uint32_t calendar_weekday(uint32_t days) {
    return weekday(days);
}

// All days representable by the 32-bit seconds counter fall in 2000..2136.
// March starts each arithmetic year, placing the leap day at its end.
static inline uint32_t date_parts(uint32_t days, uint8_t *date) {
    uint32_t year = 100, month = 1;
    date[3] = weekday(days);
    if (days >= 60) {
        if (days >= 36584) { // 1 March 2100, after the skipped leap day
            days -= 36584;
            year = 200;
        } else {
            days -= 60;
        }
        year += 4 * (days / 1461);
        days %= 1461;
        if (days >= 730) {
            days -= 730;
            year += 2;
        }
        if (days >= 365) {
            days -= 365;
            year++;
        }
        if (days >= 306) {
            days -= 306;
            year++;
        } else {
            month = 3;
            if (days >= 153) {
                days -= 153;
                month = 8;
            }
            month += 2 * (days / 61);
            days %= 61;
        }
    }
    if (days >= 31) {
        days -= 31;
        month++;
    }
    date[0] = year;
    date[1] = month;
    date[2] = days + 1;
    return year;
}

// 0x08020dbc
uint32_t calendar_date(uint32_t days, uint8_t *date) {
    return date_parts(days, date);
}

// 0x08020e5a. When date is null the return register receives the saved R3.
// Model the observed register effect without assuming a public API contract.
uint32_t calendar_split(uint32_t seconds, uint8_t *time, uint8_t *date,
                        uint32_t incoming_r3) {
    uint32_t days = seconds / 86400;
    if (time) {
        uint32_t remainder = seconds % 86400;
        time[0] = remainder % 60;
        time[1] = (remainder / 60) % 60;
        time[2] = remainder / 3600;
    }
    return date ? date_parts(days, date) : incoming_r3;
}

// 0x08020ea0. Months are 1..12 and year is measured from 1900.
uint32_t calendar_length(uint32_t month, uint32_t year) {
    if (month == 2)
        return 28 + (year % 4 == 0 && year != 0 && year != 200);
    return 30 + ((month + (month >= 8)) & 1);
}
