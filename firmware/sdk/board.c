#include PLATFORM_HEADER
#include "stack/include/ember.h"
#include "hal/hal.h"

void neo_board_up(void) {
  GPIO_PAOUT = 0x28;
  GPIO_PBOUT = 0x07;
  GPIO_PCOUT = 0x25;
  GPIO_PACFGL = 0x1949;
  GPIO_PACFGH = 0x1199;
  GPIO_PBCFGL = 0x4891;
  GPIO_PBCFGH = 0x0001;
  GPIO_PCCFGL = 0x1104;
  GPIO_PCCFGH = 0x4444;
  GPIO_DBGCFG &= ~0x10u;
}

void neo_board_down(void) {
  GPIO_PAOUT = 0x2f;
  GPIO_PBOUT = 0x56;
  GPIO_PCOUT = 0x25;
  GPIO_PACFGL = 0x1888;
  GPIO_PACFGH = 0x1188;
  GPIO_PBCFGL = 0x8811;
  GPIO_PBCFGH = 0x8881;
  GPIO_PCCFGL = 0x8118;
  GPIO_PCCFGH = 0x1818;
}

// No separate activity LED identified on this board.
volatile boolean neo_radio_active;
void halStackIndicateActivity(boolean on) { neo_radio_active = on; }

// The powered router loop does not request GPIO wake events.
void halSleep(SleepModes mode) { halSleepWithOptions(mode, 0); }
