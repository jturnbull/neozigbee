// EM357 GNU startup. Tables use the SDK 5.0 ABI and NVIC configuration.
#include PLATFORM_HEADER
#include "stack/include/ember.h"

#include "hal/hal.h"
#include "hal/micro/cortexm3/memmap.h"
#include "hal/micro/cortexm3/cstartup-iar-common.h"
#include "stack/config/config.h"

extern char __stack_start[], __data_source[], __data_start[], __data_end[];
extern char __bss_start[], __bss_end[], __debug_start[], __debug_end[];
extern char __heap_end[], __simee_start[], __simee_end[], __image_end[],
    __noinit_start[];
extern void neo_main(void);

void Default_Handler(void) {
  __asm__ volatile("cpsid i" ::: "memory");
  for (;;)
    __asm__ volatile("wfi");
}

// Keep real SDK and board ISR definitions in preference to unhandled slots.
#define PERM_EXCEPTION(n, f, p)
#define EXCEPTION(n, f, p)                                                     \
  void f(void) __attribute__((weak, alias("Default_Handler")));
#include NVIC_CONFIG
#undef EXCEPTION

__attribute__((section(".vectors")))
const HalVectorTableType __vector_table[] = {
    [0] = {.topOfStack = __stack_end},
#define EXCEPTION(n, f, p) [n] = {.ptrToHandler = f},
#include NVIC_CONFIG
#undef EXCEPTION
};

static const uint8_t priorities[] = {
#define EXCEPTION(n, f, p) [n] = (p) << 3,
#include NVIC_CONFIG
#undef EXCEPTION
};

_Static_assert(sizeof(__vector_table) == 36 * 4, "EM357 vectors");
_Static_assert(sizeof(HalAppAddressTableType) == 172, "EmberZNet 5.0 AAT");
__attribute__((section(".aat")))
const HalAppAddressTableType halAppAddressTable = {
    .baseTable = {__stack_end, halEntryPoint, halNmiIsr, halHardFaultIsr,
                  APP_ADDRESS_TABLE_TYPE, AAT_VERSION, __vector_table},
    .platInfo = PLAT,
    .microInfo = MICRO,
    .phyInfo = PHY,
    .aatSize = sizeof(HalAppAddressTableType),
    .softwareVersion = SOFTWARE_VERSION,
    .softwareBuild = EMBER_BUILD_NUMBER,
    .pageRanges = {[0 ... 5] = {0xff, 0xff}},
    .simeeBottom = __simee_start,
    .bootloaderReserved = {[0 ... 7] = UINT32_MAX},
    .debugChannelBottom = __debug_start,
    .noInitBottom = __noinit_start,
    .appRamTop = __bss_end,
    .globalTop = __bss_end,
    .cstackTop = __stack_end,
    .initcTop = __image_end,
    .codeTop = __text_end,
    .cstackBottom = __stack_start,
    .heapTop = __heap_end,
    .simeeTop = __simee_end,
    .debugChannelTop = __debug_end};

#define SYSTEM_REG(address) (*(volatile uint32_t *)(address))

void Reset_Handler(void) {
  VREG = 0x307;
  CPU_CLKSEL = 1;
  __asm__ volatile("cpsid i" ::: "memory");
  SYSTEM_REG(0xe000edfc) &= ~1u;
  // Reset diagnostics overlay the beginning of the Ember heap. Consume
  // the signature before the stack can allocate or reuse this region.
  const char *src = __data_source;
  for (volatile char *p = __data_start; p < __data_end; ++p)
    *p = *src++;
  for (volatile char *p = __bss_start; p < __bss_end; ++p)
    *p = 0;
  // Cold boot uses the full oscillator sequence in halInit. Starting the
  // wake-from-sleep sequence here leaves the radio waiting on a stopped SysTick.
  __asm__ volatile("dsb" ::: "memory");
  halInternalClassifyReset();

  SYSTEM_REG(0xe000ed08) = (uintptr_t)__vector_table;
  SYSTEM_REG(0xe000ed0c) = (0x5fau << 16) | (PRIGROUP_POSITION << 8);
  SYSTEM_REG(0xe000ed14) = (1u << 9) | (1u << 4);
  SYSTEM_REG(0xe000ed24) = 7u << 16;
  for (unsigned i = 4; i < sizeof priorities; ++i) {
    volatile uint8_t *base =
        (volatile uint8_t *)(i < 16 ? 0xe000ed18u : 0xe000e400u);
    base[i - (i < 16 ? 4 : 16)] = priorities[i];
  }
  __asm__ volatile("dsb\nisb" ::: "memory");
  halInternalInitCStackRegion();
  INTERRUPTS_OFF();
  __asm__ volatile("cpsie i" ::: "memory");
  neo_main();
  Default_Handler();
}
void halEntryPoint(void) __attribute__((alias("Reset_Handler")));
