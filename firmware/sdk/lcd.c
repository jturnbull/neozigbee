#include PLATFORM_HEADER
#include "lcd.h"

Display neo_display;
enum { OFF, READY, RETRY };
static uint8_t ready;

// v35 0x08025f98. SC2 is also used for the RTC, so reclaim it for each frame.
static void spi_begin(void) {
  SC2_MODE = SC2_MODE_DISABLED;
  GPIO_PACFGL = (GPIO_PACFGL & ~0xfffu) | 0x949;
  SC2_RATELIN = 4;
  SC2_RATEEXP = 0;
  SC2_SPICFG = SC_SPIMST;
  INT_SC2FLAG = 0;
  SC2_MODE = SC2_MODE_SPI;
}

// The touch controller and LCD share SC2. A failed transfer must not
// hang the regulation loop. Release chip select and retry on the next frame.
int neo_spi_idle(void) {
  for (unsigned i = 0; i < 4096; i++)
    if (SC2_SPISTAT & SC_SPITXIDLE) return 1;
  SC2_MODE = SC2_MODE_DISABLED;
  return 0;
}

// 0x08025fce drains the received byte after the transmitter goes idle.
static void spi_byte(uint8_t value) {
  if (ready != READY) return;
  SC2_DATA = value;
  if (!neo_spi_idle()) {
    ready = RETRY;
    return;
  }
  (void)SC2_DATA;
}

static void command(uint8_t value) {
  GPIO_PCCLR = 4;
  spi_byte(value);
  GPIO_PCSET = 4;
}

// 0x08023cf4, 0x080263a8 and 0x080265b4. Preserve the current blink phase.
void neo_lcd_init(void) {
  for (unsigned i = 0; i < sizeof neo_display.pixels; ++i) {
    neo_display.pixels[i] = 0;
    neo_display.mask[i] = 0xff;
  }
  neo_display.dirty = 1;
  GPIO_DBGCFG |= GPIO_DEBUGDIS;
  uint32_t config = GPIO_PCCFGL;
  GPIO_PCCLR = 8;
  GPIO_PCSET = 4;
  GPIO_PCCFGL = (config & ~0xff00u) | 0x1100;

  ready = READY;
  spi_begin();
  command(0xeb);
  // 0x08026646 sends address zero followed by 64 zero bytes.
  GPIO_PCCLR = 4;
  spi_byte(0x80);
  spi_byte(0);
  for (unsigned i = 0; i < 64; ++i)
    spi_byte(0);
  GPIO_PCSET = 4;
  command(0xd0);
  GPIO_PCCLR = 8;
  command(0xcc);
  GPIO_PCSET = 4;
}

// 0x08023d14, 0x080263f8 and 0x08026606. Refresh on a change or at
// either blink boundary. The second half of the cycle suppresses masked bits.
void neo_lcd_service(void) {
  Display *d = &neo_display;
  if (++d->mode == 40)
    d->mode = 0;
  else if (d->mode != 20 && !d->dirty)
    return;
  d->dirty = 0;
  if (ready == OFF) return;
  if (ready == RETRY) {
    neo_lcd_init();
    return;
  }

  spi_begin();
  GPIO_PCCLR = 4;
  spi_byte(0x80);
  spi_byte(0);
  for (unsigned i = 0; i < sizeof d->pixels; ++i)
    spi_byte(d->mode < 20 ? d->pixels[i] : d->pixels[i] & d->mask[i]);
  GPIO_PCSET = 4;
  GPIO_PCSET = 4; // 0x080265ec also releases PC2 after the transfer.
}
