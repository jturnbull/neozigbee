/* EM357 with 8 KiB bootloader and 8 KiB simulated EEPROM. */
ENTRY(Reset_Handler)
MEMORY {
  APP (rx) : ORIGIN = 0x08002000, LENGTH = 162K
  SIM (r) : ORIGIN = 0x0802e000, LENGTH = 8K
  RAM (rw) : ORIGIN = 0x20000000, LENGTH = 12K
}
halBootloaderAddressTable = 0x08000000;
halFixedAddressTable = 0x08040000;
halResetInfo = ORIGIN(RAM);
SECTIONS {
  .text : {
    __text_start = .;
    KEEP(*(.aat))
    . = ALIGN(256);
    KEEP(*(.vectors))
    KEEP(*neo_*.o(.text .text.*))
    *(.text .text.*) *(.rodata .rodata.*)
    __text_end = .;
  } > APP
  .heap (NOLOAD) : {
    EMHEAP$$Base = .;
    KEEP(*(EMHEAP))
    EMHEAP_overlay$$Limit = .;
    __heap_end = .;
  } > RAM
  /* Stack bounds and debug channel from v35 AAT offsets 156, 144 and 128.
     The SDK rounds the guard down to a 32-byte boundary. */
  .stack 0x20000f20 (NOLOAD) : {
    __stack_guard = .;
    . += 40;
    __stack_start = .;
    CSTACK$$Base = .;
    . += 0x758;
    __stack_end = .;
  } > RAM
  .data : {
    __data_start = .;
    *(.data .data.*)
    __data_end = .;
  } > RAM AT>APP
  __data_source = LOADADDR(.data);
  __image_end = LOADADDR(.data) + SIZEOF(.data);
  .bss (NOLOAD) : {
    __bss_start = .;
    *(.bss .bss.* COMMON)
    __bss_end = .;
  } > RAM
  .noinit (NOLOAD) : {
    __noinit_start = .;
    *(.noinit .noinit.* APP_RAM)
    __noinit_end = .;
  } > RAM
  .debug_channel 0x20002fe0 (NOLOAD) : {
    __debug_start = .;
    KEEP(*(DEBUG_CHANNEL))
    __debug_end = .;
  } > RAM
  .simee (NOLOAD) : { __simee_start = .; KEEP(*(SIMEE)) __simee_end = .; } > SIM
}
ASSERT(halAppAddressTable == ORIGIN(APP), "AAT misplaced")
ASSERT(__vector_table == ORIGIN(APP) + 256, "Vector table misplaced")
ASSERT(__debug_end <= ORIGIN(RAM) + LENGTH(RAM), "Debug channel overflow")
