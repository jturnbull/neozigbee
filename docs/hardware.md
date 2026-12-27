# Hardware and development access

[Wireless installation](../README.md#boot-the-neohub-from-the-card) uses the neoHub’s microSD slot and SW2 boot switches. Neither board needs a debug connection for installation.

## neoHub V2 Rev C

### SW2 boot switches

The two DIP switches on SW2 select the boot device at power-up. The card starts its own [U-Boot loader](hub.md#how-the-card-boots). Internal boot uses the original loader on the eMMC.

| Boot from | SW2 switch 1 | SW2 switch 2 |
| --- | --- | --- |
| Maintenance microSD card | Towards ON | Towards ON |
| Internal eMMC | Away from ON | Away from ON |

Starting Linux from the card let me examine the original installation and back it up before changing anything. The [installer](../README.md#back-up-and-install-the-hub-software) then puts the bridge files on partition 4 and replaces the boot filesystem on partition 1. Once you’ve installed it, selecting internal storage boots the modified system. Removing the card alone won’t restore the original software.

### J1 serial console

Pin 1 is at the marked ground end of J1. The boot log on pin 2 identifies which system started before Ethernet comes up.

| J1 pin | Observation |
| --- | --- |
| 1 | Ground |
| 2 | Serial output from the hub at 115200 baud, 8 data bits, no parity and 1 stop bit |
| 3 and 4 | Unverified |

I captured the serial output without measuring the signal voltage.

### Processor, radio and storage

U-Boot reported a Freescale i.MX6UL revision 1.2 running at 396 MHz with 512 MiB of RAM. The original hub ran U-Boot 2015.04, Linux 4.1.15 and Heatmiser software version 2218.

The Zigbee radio has its own processor. The hub application communicates with it over UART2 (`/dev/ttymxc1`) at 115200 baud with hardware flow control. That’s a separate port from J1. I haven’t identified the radio chip. [Retiring the network](../README.md#retire-the-original-network) leaves the chip powered.

The eMMC identified itself as `004GA0`. Its user area contained 3,959,422,976 bytes, divided into 512-byte sectors.

| Partition | First sector | Size | Contents |
| --- | ---: | ---: | --- |
| 1 | 8,192 | 8 MiB | Linux kernel and device trees |
| 2 | 24,576 | 512 MiB | Original Linux filesystem and Heatmiser applications |
| 3 | 1,073,152 | 101 MiB | Configuration, device list and thermostat update files |
| 4 | 1,280,000 | 3,151 MiB | Frequently updated data and, after installation, the bridge files |

The two 2 MiB hardware boot regions sit outside these partitions. A copy of the eMMC doesn’t capture the Zigbee processor’s own state.

## neoStat V2

The front panel I tested is marked **PCB140082 V2-C**. The firmware targets a Silicon Labs EM357 and the debug port identified an Arm Cortex-M3. The metal shield covers the chip marking. Of the 192 KiB of internal flash, the first 8 KiB hold the bootloader.

U3, the eight-pin chip above the shield, returned the identifier `BF 8C`, which identifies a 256 KiB SST25PF020B SPI flash. The thermostat keeps its settings within the first 56 KiB and stages [wireless updates](firmware.md#wireless-updates) in the remaining 200 KiB. The firmware erases the update area in 4 KiB sectors so the first erase starts exactly at the boundary.

### J6 debug header

J6 is the row of eight pads immediately below the metal shield. With the shield above the row, pin 1 is the square pad on the left. J2 is the group of ten gold pads below J6. JP1 connects the front panel to the wall base.

| J6 pin | Signal | J2 pin |
| ---: | --- | ---: |
| 1 | JTAG TDO, also used for LCD select | 2 |
| 2 | JTAG TDI | 4 |
| 3 | SWCLK / JTAG TCK | 6 |
| 4 | Processor nRESET, active low | 8 |
| 5 | SWDIO / JTAG TMS | 7 |
| 6 | Ground, connected to the shield and U3 pin 4 | 5 |
| 7 | JTAG nJRST | 3 |
| 8 | 3.3 V supply, connected to U3 pin 8 | 1 |

### Serial Wire Debug

I used a Raspberry Pi 4 as an adapter for the standard Arm Serial Wire Debug (SWD) interface. The LCD initialisation code disables debug access because the display shares pins with the debugger. I connected under reset, holding J6 pin 4 low while establishing the SWD connection on pins 3 and 5. See [Silicon Labs AN845, section 7.1](https://www.silabs.com/documents/public/application-notes/AN845.pdf#page=8).

### J2 programming pads

With the shield above J6, the upper row of J2 is the one nearest J6. The pin numbers follow [Silicon Labs TS7, figure 4 and table 4](https://www.silabs.com/documents/public/miscellaneous/TS7.pdf#page=8).

| Row | Left | Second | Centre | Fourth | Right |
| --- | --- | --- | --- | --- | --- |
| Upper | 9 · PTF | 7 · SWDIO | 5 · GND | 3 · nJRST | 1 · 3.3 V |
| Lower | 10 · PTD | 8 · nRESET | 6 · SWCLK | 4 · JTDI | 2 · JTDO |

I measured continuity between all eight J6 pins and the corresponding J2 pads and confirmed the reset, SWD and TDO signals in use. The TDI, nJRST and trace signal names come from the Silicon Labs pinout.
