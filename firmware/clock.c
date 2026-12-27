// Date-to-seconds direction of the v35 clock. No hardware access.
#include <stdint.h>

static inline uint32_t day_count(const uint8_t *date) {
    if (date[0] < 100) return 0;
    unsigned year = date[0] - 100, month = date[1];
    // Count leap days since January 2000, adding this year's after February.
    unsigned leap = (year + 3) / 4 - (year > 100);
    if (month > 2 && year % 4 == 0 && year != 100) leap++;
    unsigned offset = (367 * month - 362) / 12 - (month > 2 ? 2 : 0);
    return year * 365 + leap + offset + date[2] - 1;
}

uint32_t day_number(const uint8_t *date) {
    return day_count(date);
}

static inline uint32_t timestamp(const uint8_t *time, const uint8_t *date) {
    uint32_t seconds = date ? day_count(date) * 86400 : 0;
    if (time) seconds += time[2] * 3600 + time[1] * 60 + time[0];
    return seconds;
}

uint32_t join_clock(const uint8_t *time, const uint8_t *date) {
    return timestamp(time, date);
}

static inline unsigned decimal(uint8_t value) {
    return 10 * (value >> 4) + (value & 15);
}

int read_clock(const uint8_t raw[7], uint32_t *saved) {
    for (int i=0; i<7; ++i) {
        if (i!=3 && (raw[i] & 15)>9) return 0;
    }
    uint8_t time[] = {decimal(raw[0]&127), decimal(raw[1]&127), decimal(raw[2]&63)};
    if (raw[6] > 0x99) return 0;
    uint8_t date[] = {100 + decimal(raw[6]), decimal(raw[5]&31), decimal(raw[4]&63)};
    if (time[0]>=60 || time[1]>=60 || time[2]>=24 ||
        !date[1] || date[1]>12 || !date[2] || date[2]>31) return 0;
    static const uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (date[2] > days[date[1]-1] + (date[1] == 2 && date[0] % 4 == 0))
        return 0;
    *saved = timestamp(time,date);
    return 1;
}
