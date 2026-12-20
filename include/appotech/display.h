#ifndef APPOTECH_DISPLAY_H
#define APPOTECH_DISPLAY_H
#include <stdint.h>
#include "board.h"
#include <appotech/cdefs.h>
APX_BEGIN_DECLS
#define APX_RGB565(r,g,b) ((uint16_t)((((r)&255u)>>3)<<11 | (((g)&255u)>>2)<<5 | (((b)&255u)>>3)))
enum apx_display_state {
    APX_DISPLAY_OFF, APX_DISPLAY_INITIALIZING, APX_DISPLAY_READY,
    APX_DISPLAY_BUSY, APX_DISPLAY_ERROR
};
enum apx_display_rotation {
    APX_DISPLAY_ROTATE_0, APX_DISPLAY_ROTATE_90,
    APX_DISPLAY_ROTATE_180, APX_DISPLAY_ROTATE_270
};
/* Logical coordinates after rotation. Poll alongside apx_debug_poll().
 * Initialization resets the panel and takes approximately 0.5 seconds.
 * No vendor calls, interrupts, heap or framebuffer allocation. */
void apx_display_init(void);
void apx_display_poll(void);
enum apx_display_state apx_display_status(void);
void apx_display_shutdown(void);
void apx_display_backlight(int enabled);
/* Reject while initializing/busy; takes effect on the next fill/blit.
 * Board default is ROTATE_90: logical (x,y) maps to GRAM (y,219-x).
 * Rotation uses panel address traversal, with no framebuffer conversion. */
int apx_display_set_rotation(enum apx_display_rotation rotation);
enum apx_display_rotation apx_display_get_rotation(void);
unsigned apx_display_width(void);
unsigned apx_display_height(void);
/* Return 0 when queued, -1 on invalid bounds/stride/busy/not ready.
 * RGB565 words are CPU-native endian; the bus sends the high byte first.
 * The source must remain valid and unchanged until READY or ERROR.
 * stride_pixels is the distance between row starts, including padding. */
int apx_display_blit(unsigned x,unsigned y,unsigned width,unsigned height,
                     const uint16_t *pixels,unsigned stride_pixels);
/* RGB565 in DDR, even width/height. Converts two rows per poll into a complete
 * NV21 frame, then uses one compositor/LCD DMA transfer. The linker reserves
 * 64 KiB at 0x02210000 for this static workspace; no heap allocation.
 * Conversion subsamples chroma in 2x2 blocks. Source lifetime matches blit. */
int apx_display_blit_dma(unsigned x,unsigned y,unsigned width,unsigned height,
                        const uint16_t *pixels);
/* One DMA frame from full-range BT.601 NV21: Y and interleaved V,U planes.
 * Even width/height, 32-byte aligned DDR planes and byte pitch divisible by 32.
 * Each plane must span pitch*height and pitch*height/2 respectively.
 * Both buffers must stay unchanged until READY or ERROR. */
int apx_display_blit_nv21(unsigned x,unsigned y,unsigned width,unsigned height,
                         const uint8_t *luma,const uint8_t *chroma,unsigned pitch_bytes);
int apx_display_fill(unsigned x,unsigned y,unsigned width,unsigned height,uint16_t color);
uint32_t apx_display_pixels_sent(void);
uint32_t apx_display_timeouts(void);
uint32_t apx_display_dma_transfers(void);
uint32_t apx_display_last_transfer_ticks(void);
/* Tearing-effect synchronisation, only on boards that define APX_LCD_TE_SYNC (with the ST7789 driver elsewhere set returns -1 and the
 * info is all zero; display.c, the Action Vision's driver, does not have these two functions).
 * Off by default. When on, every DMA frame is triggered at the panel's TE event as the LCD controller reports it (a804 bit 4),
 * waited for inside apx_display_poll for at most APX_LCD_TE_TIMEOUT_TICKS; a frame whose wait times out is sent unsynchronised,
 * and after three such frames in a row the synchronisation switches itself off. Enabling needs READY and measures the TE period
 * (blocks for about five panel refreshes, at most five timeouts). */
struct apx_display_te_info {
    uint32_t enabled,synced,timeouts;      /* 1 while on; frames started at a TE event; frames started without one */
    uint32_t last_wait_ticks,max_wait_ticks,period_ticks; /* 32768 Hz ticks; period 0: no TE event seen when enabling */
};
int apx_display_set_te_sync(int enabled);
void apx_display_get_te_info(struct apx_display_te_info *info);
APX_END_DECLS
#endif
