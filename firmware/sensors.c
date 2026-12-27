// Offline sensor model for neoStat v35. The test supplies synthetic inputs
// in the same order and width as the original settings and runtime records.
#include "sensors.h"
#include "temperature_units.h"

// Initialised RAM at 0x200019a4. Index 255 means no secondary probe.
static const uint8_t source[5][2] = {{0,255},{2,255},{3,3},{0,3},{2,3}};

// 0x0801bb2e and 0x0801bb5c. The change test precedes normalisation.
void select_sensor(Sensors *s, uint8_t value) {
    if (s->selector != value) {
        s->selector = value > 4 ? 0 : value;
        s->dirty |= 0x90;
    }
}

void combine_sensor(Sensors *s, uint8_t value) {
    if (s->combination != value) {
        s->combination = value;
        s->dirty |= 0x90;
    }
}

// 0x0801d48c and 0x0801d412. These getters expect a valid selector.
int primary_index(Sensors *s) { return s->selector < 5 ? source[s->selector][0] : 255; }

int secondary(Sensors *s) {
    if (s->selector >= 5) return MISSING;
    int index = source[s->selector][1];
    return index == 255 ? MISSING : s->stored[index];
}

// 0x0801dca4
void record_hub(Sensors *s, int value) {
    s->hub = value;
    s->stamp = s->now;
}

// 0x0801a0be
int raw_reading(Sensors *s, unsigned index) {
    return index < 4 ? s->raw[index] : MISSING;
}

// 0x0801ca50. The additional read of channel 1 in v35 has no RAM effect.
int calibrated(Sensors *s, unsigned index) {
    int x = raw_reading(s, index);
    if (x != MISSING) {
        if (index == 0) {
            if (s->correction_mode == 2 && s->correction != MISSING) {
                int q = s->correction / 16;
                x -= q * 7 / 10 + q * q / 3600;
            } else {
                x -= 207;
            }
        }
        x = (int16_t)x;
        if (x != MISSING && s->offset[index] != MISSING)
            x = (int16_t)(x + s->offset[index]);
    }
    if (x == MISSING) return MISSING;
    int origin = s->unit ? 0 : ORIGIN;
    int step = scale(s->unit) / 10;
    int adjusted = (int16_t)(x - origin);
    return (int16_t)(origin + ((adjusted + (adjusted > 0 ? step / 2 : -step / 2)) / step) * step);
}

// Shared tail at 0x0801d3a8. Timestamp subtraction wraps at 32 bits.
static int effective(Sensors *s, int reading) {
    if (!(s->flags & 0x100)) {
        if (s->combination) s->hub = MISSING;
    } else if (!(s->flags & 0x1000) || s->now - s->stamp >= 720) {
        if (s->hub != MISSING) record_hub(s, MISSING);
    } else if (s->hub != MISSING) {
        if (s->combination == 0x40) return s->hub;
        if (s->combination == 0x80) {
            if (reading == MISSING) return s->hub;
            return (int16_t)(reading + s->hub) / 2;
        }
    }
    return reading;
}

// 0x0801d436 and 0x0801d464. Channel 3 bypasses the shared tail.
int live_reading(Sensors *s) {
    int index = primary_index(s);
    int reading = calibrated(s, index);
    return index == 3 ? reading : effective(s, reading);
}

int cached_reading(Sensors *s) {
    int index = primary_index(s);
    if (index >= 4) return MISSING;
    int reading = s->stored[index];
    return index == 3 ? reading : effective(s, reading);
}
