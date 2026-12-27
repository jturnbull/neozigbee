#pragma once
#include "schedule_extra.h"
typedef struct {
  Settings settings;
  Runtime runtime;
  uint32_t wall, uptime;
  uint8_t channel;
} Snapshot;

extern Snapshot snapshot;
void mark_report(uint16_t block);
unsigned report_tick(void);
extern Report reports[11];
extern uint32_t dirty;
uint8_t schedule_write(Settings *, unsigned, unsigned, unsigned,
                       const uint8_t *);

void neo_set_units(Snapshot *, int);
void neo_target(Snapshot *, int);
void neo_secondary_target(Snapshot *, int);
uint8_t status_write(Snapshot *, unsigned, unsigned, unsigned, const uint8_t *);
uint8_t status_bit(Snapshot *, unsigned, unsigned, unsigned, unsigned);
extern uint8_t neo_leave_requested;
void neo_hold_targets(int, int);
int neo_set_time(Snapshot *, uint32_t);
void neo_expire(Settings *, uint32_t, uint32_t);
void neo_contact_tick(void);
void neo_normalise(Snapshot *);
void neo_route(Snapshot *);
