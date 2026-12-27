#include PLATFORM_HEADER
#include "stack/include/ember.h"
#include "hal/hal.h"
#include "flash.h"

enum { SELECT = 1u << 3 };
static uint16_t ready;

// 0x08022ee6 and 0x08025f98. Clock rate differs from the LCD.
static void begin(void) {
  SC2_MODE = SC2_MODE_DISABLED;
  GPIO_PACFGL = (GPIO_PACFGL & ~0xfffu) | 0x949;
  SC2_RATELIN = 2;
  SC2_RATEEXP = 2;
  SC2_SPICFG = SC_SPIMST;
  INT_SC2FLAG = 0;
  SC2_MODE = SC2_MODE_SPI;
  GPIO_PACLR = SELECT;
}

// 0x08025fce and 0x08026004. Bound the idle wait and propagate invalid
// receive status so that a disconnected flash cannot look like erased data.
static int transfer(uint8_t out, uint8_t *in) {
  SC2_DATA = out;
  for (unsigned i = 0; i < 4096; i++) {
    if (!(SC2_SPISTAT & SC_SPITXIDLE))
      continue;
    if (in && !(SC2_SPISTAT & SC_SPIRXVAL))
      return 0;
    uint8_t value = SC2_DATA;
    if (in)
      *in = value;
    return 1;
  }
  return 0;
}

static int command(uint8_t opcode, uint32_t address) {
  GPIO_PACLR = SELECT;
  return transfer(opcode, 0) && transfer(address >> 16, 0) &&
         transfer(address >> 8, 0) && transfer(address, 0);
}

// 0x08022e50, 0x080232ba and the five manufacturer/device pairs at
// 0x08023368. No write-enable, status modification or erase operations.
int neo_flash_init(void) {
  uint8_t manufacturer, device, status;
  ready = 0;
  halResetWatchdog();
  GPIO_PACFGL = (GPIO_PACFGL & ~0xf000u) | 0x1000;
  GPIO_PASET = SELECT;
  begin();
  int ok = command(0x90, 0) && transfer(0xff, &manufacturer) &&
           transfer(0xff, &device);
  (void)GPIO_PAIN;
  GPIO_PASET = SELECT;
  GPIO_PASET = SELECT;
  if (!ok)
    return 0;
  GPIO_PACLR = SELECT;
  ok = transfer(5, 0) && transfer(0xff, &status);
  GPIO_PASET = SELECT;
  halResetWatchdog();
  if (!ok)
    return 0;
  switch ((manufacturer << 8) | device) {
  case 0xbf8c:
  case 0xbf43:
  case 0xc811:
  case 0xc812:
  case 0x1f12:
    ready = (manufacturer << 8) | device;
  }
  return ready != 0;
}

// 0x08022f80 surrounded by the filesystem bus acquire/release pair.
int neo_flash_read(uint32_t address, uint8_t *dst, uint16_t length) {
  if (!ready || (!dst && length) || address > 0xffffffu ||
      length > 0x1000000u - address)
    return 0;
  begin();
  int ok = command(3, address);
  while (ok && length--)
    ok = transfer(0xff, dst++);
  GPIO_PASET = SELECT;
  GPIO_PASET = SELECT;
  return ok;
}

// 0x08023006 and 0x0802306a. Each status poll must finish before
// another device takes over SC2. A stuck flash fails the operation.
static int opcode(uint8_t op) {
  GPIO_PACLR = SELECT;
  int ok = transfer(op, 0);
  GPIO_PASET = SELECT;
  return ok;
}
static int finish(int sent) {
  GPIO_PASET = SELECT;
  if (!sent)
    return 0;
  GPIO_PACLR = SELECT;
  int ok = transfer(5, 0);
  uint8_t status = 1;
  for (unsigned i = 0; ok && (status & 1) && i < 65536; i++) {
    if (i && !(i & 1023))
      halResetWatchdog();
    ok = transfer(255, &status);
  }
  GPIO_PASET = SELECT;
  return ok && !(status & 1);
}

// 0x0802303a. The file system resets protection before programming.
static int prepare(void) {
  begin();
  if (!opcode(0x50))
    return 0;
  GPIO_PACLR = SELECT;
  int ok = transfer(1, 0) && transfer(0, 0) && transfer(0, 0);
  GPIO_PASET = SELECT;
  return ok;
}

// The bootloader's erase primitive sends 0x52 (32 KiB). Its first
// erase at 0xe000 also clears file sectors 8 to 13. Use 0x20 for
// individual 4 KiB sectors and keep the two address spaces separate.
static int erase_sector(uint32_t addr) {
  if (!ready || (addr & 4095))
    return 0;
  halResetWatchdog();
  return prepare() && opcode(6) && finish(command(0x20, addr));
}

enum { FILE_BYTES = 14 * 4096, FLASH_BYTES = 256 * 1024 };

int neo_flash_erase(uint32_t addr) {
  return addr < FILE_BYTES && erase_sector(addr);
}

int neo_ota_erase(uint32_t offset) {
  return offset < FLASH_BYTES - FILE_BYTES && erase_sector(FILE_BYTES + offset);
}

// 0x0802311e. SST25VF uses auto-increment words, SST25LF bytes.
static int auto_increment(uint32_t addr, const uint8_t *src, unsigned n) {
  unsigned width = ready == 0xbf8c ? 2 : 1;
  uint8_t op = width == 2 ? 0xad : 0xaf;
  if (!opcode(6))
    return 0;
  int ok = command(op, addr);
  while (ok && n) {
    ok = transfer(*src++, 0);
    if (ok && width == 2)
      ok = transfer(*src++, 0);
    ok = finish(ok);
    n -= width;
    if (ok && n) {
      GPIO_PACLR = SELECT;
      ok = transfer(op, 0);
    }
  }
  GPIO_PASET = SELECT;
  return opcode(4) && ok;
}

// 0x08023220 and 0x080231b4. Configuration writes use aligned pairs.
int neo_flash_program(uint32_t addr, const uint8_t *src, uint16_t n) {
  if (!ready || !src || !n || ((addr | n) & 1) || addr >= FILE_BYTES ||
      n > 4096 - (addr & 4095))
    return 0;
  if (!prepare())
    return 0;
  if (ready == 0xbf8c || ready == 0xbf43)
    return auto_increment(addr, src, n);
  while (n) {
    unsigned size = 256 - (addr & 255);
    if (size > n)
      size = n;
    if (!opcode(6))
      return 0;
    int ok = command(2, addr);
    for (unsigned i = 0; ok && i < size; i++)
      ok = transfer(src[i], 0);
    if (!finish(ok))
      return 0;
    src += size;
    addr += size;
    n -= size;
  }
  return 1;
}
