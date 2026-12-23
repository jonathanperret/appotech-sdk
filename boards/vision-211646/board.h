#ifndef APPOTECH_BOARD_H
#define APPOTECH_BOARD_H
#define APX_BOARD_SILVERGEAR 0
/* Vision Print Camera, model 211646 (Action article 3222538). Facts and how each was established: ../../../AGENTS.md.
 * Flash, power sequence and bootstrap are the Action Vision's; the screen side is the Silvergear's (display_st7789.c).
 * It has a thermal printer and a second sensor that this SDK does not know: APX_HAS_PRINTER stays 0 and nothing here names their pins. */
#define APX_BOARD_ID "vision-211646"
#define APX_CAMERA_COUNT 1u
#define APX_HAS_PRINTER 0
#define APX_DISPLAY_NATIVE_WIDTH 240u
#define APX_DISPLAY_NATIVE_HEIGHT 320u
#define APX_DISPLAY_WIDTH 320u
#define APX_DISPLAY_HEIGHT 240u
/* No GPIO key: all seven keys, power included, are on the ADC ladder. PB0 is the lamp here (active high), so it must not be
 * taken as an input the way the Action Vision's power key is. */
#define APX_BUTTON_INPUT_MASK 0u
#define APX_BUTTON_TOLERANCE 29u
/* Centres from the stock key table (RAM 0x02078894), in rising order. Keys measured 2026-12-20: the owner pressed UP, DOWN, BACK, M,
 * PRINT, SHUTTER, POWER in that order and a running image read 131, 916, 514, 705, 788, 240, 6 (logs/keys-165958.log). BACK is the
 * SDK's EXIT and M its MODE. */
#define APX_BUTTON_CENTERS {15,132,255,514,712,791,921}
#define APX_BUTTON_FLAGS {APX_BUTTON_POWER,APX_BUTTON_UP,APX_BUTTON_SHUTTER,APX_BUTTON_EXIT,APX_BUTTON_MODE,APX_BUTTON_PRINT,APX_BUTTON_DOWN}
/* Power is a ladder key: wait for its release before cutting the supply (power.c). */
#define APX_POWER_KEY_ON_LADDER 1
#define APX_BOARD_NAME "vision-211646-jt5295"
/* SPI NOR, 2 MiB. The cameras are not all fitted with the same chip: 5e4015 (Zbit ZB25VQ16, read from ours) or 856015
 * (Puya P25Q16H, reported by Julien Dorra from another 211646). spi.c accepts any chip; only trace.c compares the ID. */
#define APX_SPI_JEDEC 0x5e4015u
#define APX_SPI_FLASH_BYTES 0x200000u
/* The vendor bootstrap saves the ROM stack page here: this camera's flash has the same movhi r4,0 / ori r4,r4,0x1e6c at SPI 0x540. */
#define APX_SPI_BOOT_SAVED_STACK 0x1e6cu
/* Flight-recorder sectors. NOT checked to be free on this camera's flash: never build with APX_SPI_TRACE or APX_LAUNCH_TRACE_MODE for it. */
#define APX_SPI_TRACE_SECTOR 0x001ff000u
#define APX_SPI_TRACE_LAUNCH_SECTOR 0x001fe000u
#define APX_BATTERY_CALIBRATION_ADDRESS 0x1fecu /* the Action Vision's; unverified here */
#define APX_BATTERY_OFFSET_MV 20u
#define APX_SD_CLOCK_SOURCE_HZ 144000000u
#define APX_SD_CLOCK_HZ 24000000u
/* One data line only, and not overridable: the four-bit route would drive PA3, PE10 and PE11, the printer's motor phases on this board
 * (stock never takes it: its width routine is only called with 0). */
#if defined(APX_SD_BUS_WIDTH_MAX) && APX_SD_BUS_WIDTH_MAX != 1
#error "vision-211646: the SD card must stay one bit wide (PA3, PE10, PE11 are printer motor phases)"
#endif
#undef APX_SD_BUS_WIDTH_MAX
#define APX_SD_BUS_WIDTH_MAX 1
/* PA1 an input as the stock SD set-up leaves it (the SDK default makes it an output, as on the Action Vision). */
#define APX_SD_PA1_INPUT 1
#ifndef APX_CPU_MHZ
#define APX_CPU_MHZ 144
#endif
#if APX_CPU_MHZ != 96 && APX_CPU_MHZ != 144
#error Unsupported APX_CPU_MHZ
#endif
#define APX_CPU_HZ_ESTIMATE (APX_CPU_MHZ*1000000u)
#define APX_REFERENCE_HZ_ESTIMATE 32768u
/* Stock 02033a68/02024774: UART baud divider is write-only (reads zero).
 * Restore the known inherited 144MHz/115200-1 setting at teardown. */
#define APX_UART_BOOT_DIVIDER 1249u
/* Shared divider b is unchanged; compensate the codec rates for each PLL. */
#if APX_CPU_MHZ == 144
#define APX_AUDIO_SELECTOR_8000 10u
#define APX_AUDIO_SELECTOR_16000 6u
#define APX_AUDIO_SELECTOR_32000 2u
/* At 144 MHz the low rate field cannot encode 48 directly. The stock
 * recording path's bit 22 with field 31 gives the measured 8 kHz rate. */
#define APX_MIC_CONTROL_8000 0x005f4000u
#define APX_MIC_CONTROL_16000 0x00174000u
#define APX_MIC_CONTROL_32000 0x000b4000u
#else
#define APX_AUDIO_SELECTOR_8000 8u
#define APX_AUDIO_SELECTOR_16000 4u
#define APX_AUDIO_SELECTOR_32000 0u
/* Recording prescalers verified with the same shared audio clock divider b. */
#define APX_MIC_CONTROL_8000 0x001f4000u
#define APX_MIC_CONTROL_16000 0x000f4000u
#define APX_MIC_CONTROL_32000 0x00074000u
#endif
#define APX_BUTTON_GROUP 1u
#define APX_POWER_BUTTON_MASK 0u
/* Stock ad-key open also configures PB1; its analog pad assignment is unverified. */
#define APX_BUTTON_AUX_INPUT_MASK 0x0002u
#define APX_BUTTON_ADC_CHANNEL 3u
#define APX_BUTTON_ADC_DIVIDER 71u /* 144 MHz / (2*(71+1)) = 1 MHz */
/* PA7 is the stock status LED (blue) and the printer's paper sensor; UART0 can transmit on it (route 6, not used by our programs:
 * APX_UART_NO_PIN). No LED for the SDK: mask 0. */
#define APX_STATUS_LED_GROUP 0u
#define APX_STATUS_LED_MASK 0u
/* Screen: NV3030B, 8-bit MCU bus on the Silvergear's pins (stock 0x020309f8 is its 0x0203269c). Reset is the dedicated
 * 886c/8874 output and the backlight is PM54 bit 6, neither is a GPIO. Seen working with these values through tools/lcdprobe.py. */
#define APX_LCD_RESET_GROUP 1u
#define APX_LCD_RESET_MASK 0u
#define APX_LCD_BACKLIGHT_GROUP 0u
#define APX_LCD_BACKLIGHT_MASK 0u
#define APX_LCD_RS_GROUP 4u
#define APX_LCD_RS_MASK 0x0004u
#define APX_LCD_CLOCK_DIVIDER 11u /* stock panel record; the Silvergear has 15 */
/* Origin is top right with the camera held normally and the 320 axis runs right to left (owner's photo), so landscape should be
 * the driver's rotation 3 (MADCTL 0xa0); not yet seen on the screen. */
#define APX_LCD_DEFAULT_ROTATION 3u
#define APX_LCD_PIO_TIMEOUT_TICKS 164u /* approximately 5 ms */
/* The panel's tearing-effect line (PE3, input) reaches the LCD controller and the stock firmware starts each frame on it:
 * display_st7789.c can do the same when an image asks for it (apx_display_set_te_sync). Off unless asked. */
#define APX_LCD_TE_SYNC 1
#endif
