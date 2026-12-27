#ifndef DISPLAY_V35_H
#define DISPLAY_V35_H
#include <stdint.h>


typedef struct {
    uint8_t dirty, mode, reserved[2], pixels[15], gap, mask[15];
} Display;
_Static_assert(sizeof(Display) == 35, "v35 display RAM size");

void display_digit(Display *d, unsigned slot, unsigned value, unsigned action);
void display_icon(Display *d, unsigned icon, int on, int masked);
void display_days(Display *d, unsigned first, unsigned last, int groups, int masked);

#endif
