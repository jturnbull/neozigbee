#pragma once
#include <stdint.h>
// Fields have no assumed UI labels. The caller supplies one settings snapshot.
typedef struct {
    int16_t span, ref3, ref5, ref7, ref9, ref15;
    uint8_t mode;
} Context;

int field_value(int, int, int, int, int, const Context *);
