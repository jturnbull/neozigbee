// Offline v35 DCB schedule and timer reports, including the size byte.
#include "temperature_units.h"

// 0x08025444. For a partial window src starts at the first included byte
// of this day. The caller owns any gaps and bytes belonging to other days.
static inline __attribute__((always_inline)) void scatter(
    const uint8_t *src, uint8_t *out, unsigned offset, unsigned length, unsigned day) {
    const unsigned first = (day & 1u) * 12;
    const unsigned tail = day == 6 ? 19 : 37 + (day & 1u) * 6;
    for (unsigned i = 0; i < 18; ++i) {
        unsigned index = i < 12 ? first + i : tail + i - 12;
        if (index >= offset && index < offset + length)
            out[index - offset] = *src++;
    }
}

void scatter_day(const uint8_t *src, uint8_t *out, unsigned offset,
                 unsigned length, unsigned day) {
    scatter(src, out, offset, length, day);
}

// 0x080251ee branches for 0x102..0x109 only. week contains seven 24-byte
// schedule records immediately followed by seven 16-byte timer records.
int schedule_report(unsigned block, uint8_t *out, const uint8_t *week, unsigned flags) {
    if (block < 0x102 || block > 0x109) return 0x86;
    unsigned pair = (block - 0x102) % 4;
    unsigned days = pair == 3 ? 1 : 2;
    if (block >= 0x106) {
        *out++ = days * 16;
        const uint8_t *timer = week + 7 * 24 + pair * 32;
        for (unsigned i = 0; i < days * 16; ++i) out[i] = timer[i];
        return 0;
    }
    unsigned length = days * 24 + 1;
    *out++ = length;
    for (unsigned i = 12 * days; i < 18 * days + 1; ++i) out[i] = 0;
    for (unsigned day = 2 * pair; day < 2 * pair + days; ++day) {
        uint8_t row[18];
        for (unsigned i = 0; i < 6; ++i) {
            const uint8_t *p = week + day * 24 + i * 4;
            row[3*i] = p[0];
            row[3*i+1] = p[1];
            row[3*i+2] = pack_half((int16_t)(p[2] | (p[3] << 8)), !!(flags & 32));
        }
        scatter(row, out, 0, length, day);
    }
    return 0;
}
