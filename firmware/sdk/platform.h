// Compiler interface for the unmodified EM357 SDK translation units.
#pragma once
#include <stdarg.h>
#include <stdint.h>
typedef uint8_t boolean;
typedef uint8_t int8u;
typedef int8_t int8s;
typedef uint16_t int16u;
typedef int16_t int16s;
typedef uint32_t int32u;
typedef int32_t int32s;
typedef uint64_t int64u;
typedef int64_t int64s;
typedef uintptr_t PointerType;
#define HAL_HAS_INT64
#define _HAL_USE_COMMON_PGM_
#define _HAL_USE_COMMON_DIVMOD_
#define _HAL_USE_COMMON_MEMUTILS_
#define BIGENDIAN_CPU 0
#define PLATCOMMONOKTOINCLUDE
#include "hal/micro/cortexm3/em35x/regs.h"
#include "hal/micro/generic/compiler/platform-common.h"
#define MAIN_FUNCTION_PARAMETERS void
#define NO_STRIPPING __attribute__((used))
#define WEAK(symbol) __attribute__((weak)) symbol
#define NO_OPERATION() __asm__ volatile("nop")
#define NTOHS(x) __builtin_bswap16(x)
#define NTOHL(x) __builtin_bswap32(x)
#define UNUSED __attribute__((unused))
#define SIGNED_ENUM
#define halResetWatchdog() halInternalResetWatchDog()
#define SET_REG_FIELD(r, f, v)                                                 \
  ((r) = ((r) & ~f##_MASK) | ((int32u)(v) << f##_BIT))
#define simulatedTimePasses()
#define simulatedTimePassesMs(ms)
#define simulatedSerialTimePasses()
void halInternalAssertFailed(const char *, int);
#define assert(x) ((x) ? (void)0 : halInternalAssertFailed(__FILE__, __LINE__))
#define NVIC_CONFIG "hal/micro/cortexm3/nvic-config.h"
#define VAR_AT_SEGMENT(declaration, section_name)                              \
  declaration __attribute__((section(section_name)))
#define __EMHEAP__ "EMHEAP"
extern int8u _disableBasePri(void);
extern void _writeBasePri(int8u);
extern void _enableBasePri(void);
extern boolean _basePriIsDisabled(void);
#define DECLARE_INTERRUPT_STATE int8u saved_priority
#define DISABLE_INTERRUPTS() (saved_priority = _disableBasePri())
#define RESTORE_INTERRUPTS() _writeBasePri(saved_priority)
#define INTERRUPTS_OFF() ((void)_disableBasePri())
#define INTERRUPTS_ON() _enableBasePri()
#define INTERRUPTS_ARE_OFF() _basePriIsDisabled()
#define ATOMIC(body)                                                           \
  {                                                                            \
    DECLARE_INTERRUPT_STATE;                                                   \
    DISABLE_INTERRUPTS();                                                      \
    {body} RESTORE_INTERRUPTS();                                               \
  }
#define ATOMIC_LITE(body) ATOMIC(body)
#define DECLARE_INTERRUPT_STATE_LITE DECLARE_INTERRUPT_STATE
#define DISABLE_INTERRUPTS_LITE() DISABLE_INTERRUPTS()
#define RESTORE_INTERRUPTS_LITE() RESTORE_INTERRUPTS()
extern void _setPriMask(void);
extern void _clearPriMask(void);
extern void _executeBarrierInstructions(void);
#define STACK_FILL_VALUE 0xcdcdcdcdu
extern char __stack_end[], __text_start[], __text_end[];
#define STACK_SEGMENT_END ((int32u *)__stack_end)
#define CODE_SEGMENT_BEGIN ((void *)__text_start)
#define CODE_SEGMENT_END ((void *)__text_end)
