#pragma once
#include "persistence.h"

// Byte addresses relative to the SST25. Return 1 only on a complete read.
typedef int (*NeoRead)(uint32_t address, uint8_t *dest, uint16_t length);

// Bits 0..3 identify complete files 5..8. neo_load separately checks CRCs.
// Missing files are filled with 0xff.
unsigned neo_read_files(NeoFiles *files, NeoRead read);

typedef int (*NeoProgram)(uint32_t address, const uint8_t *src,
                          uint16_t length);
typedef int (*NeoErase)(uint32_t address);
// Returns the NEO_SETTINGS and NEO_SYSTEM bits whose two files committed.
unsigned neo_write_files(const NeoFiles *, unsigned mask, NeoRead, NeoProgram,
                         NeoErase);

// Mount-time recovery for blank, interrupted and orphaned sectors.
int neo_recover(NeoRead read, NeoProgram program, NeoErase erase);
extern unsigned neo_absent_records;
