#pragma once

// GPIO record at 0x200018a4 after v35 initialises RAM. The radio mask
// at +36 is zero. The SDK can use its compile-time board interface.
void neo_board_up(void);
void neo_board_down(void);
#define halInternalPowerUpBoard() neo_board_up()
#define halInternalPowerDownBoard() neo_board_down()
#define halInternalInitBoard()                                                 \
  do {                                                                         \
    neo_board_up();                                                            \
    halInternalRestartUart();                                                  \
  } while (0)
