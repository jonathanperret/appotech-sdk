/* apx_app_launch: start another SDK image from a .apx file (tools/pack_app.py) on the SD card. See include/appotech/app_launch.h.
 *
 * The new image's reserved windows are rebuilt byte for byte (segment data, zero elsewhere) in two passes:
 *  - outside the running image's own footprint (its code/data/heap window, stack, display workspace, extra bank, buffers): written in
 *    place right away, through FatFs;
 *  - inside it: staged in the free DDR below 0x02080000 (the loader's scratch, unused by a running SDK) and recorded as copy/zero jobs.
 * Then the peripherals are shut down like the BootROM hand-off (src/runtime.c), the clock returns to the loader's 96 MHz, and the
 * position-independent trampoline (src/app_launch_tramp.S), copied to 0x0207f000, runs the jobs, flushes the caches and jumps. */
#include <appotech/app_launch.h>
#include <appotech/clock.h>
#include <appotech/exception.h>
#include <appotech/soc.h>
#include <appotech/storage.h>
#include <appotech/watchdog.h>
#include "board.h"
#include <stdio.h>
#include <string.h>

#define APX_APP_MAGIC 0x41585041u /* 'APXA' */
#define MAX_WINDOWS 8
#define MAX_SEGMENTS 16
#define MAX_PROTECTED 8
#define CLAIM_START 0x02080000u
#define CLAIM_END 0x02400000u
#define STAGE_START 0x02000000u
#define JOBS_ADDRESS 0x0207e000u
#define TRAMPOLINE_ADDRESS 0x0207f000u
#define STAGE_END JOBS_ADDRESS
#define MAX_JOBS ((TRAMPOLINE_ADDRESS - JOBS_ADDRESS - 8u) / 12u)

struct header {
    uint32_t magic, version, header_bytes, entry, window_count, segment_count;
    char board[32], build_id[24];
    uint32_t clock_policy, header_crc, reserved[2];
};
_Static_assert(sizeof(struct header) == 0x60, ".apx header is 96 bytes (tools/pack_app.py)");
struct window { uint32_t base, length; };
struct segment { uint32_t address, bytes, memory_bytes, crc, offset; };
struct range { uintptr_t start, end; };

extern unsigned char __display_dma_start[], __display_dma_end[], __extra_ram_start[], __extra_ram_end[];
extern unsigned char __large_buffer_start[], __large_buffer_end[], __stack_bottom[], __stack_top[];
extern unsigned char __heap_end[];
extern unsigned char __app_window_start[] __attribute__((weak)), __app_window_end[] __attribute__((weak));
extern unsigned char __codec_ram_used_end[] __attribute__((weak));
extern unsigned char apx_app_trampoline_start[], apx_app_trampoline_end[];
extern uint32_t apx_boot_context[6];
extern void apx_printer_shutdown(void), apx_camera_shutdown(void), apx_mic_shutdown(void), apx_audio_shutdown(void),
    apx_jpeg_shutdown(void), apx_uart_shutdown(void), apx_spi_shutdown(void), apx_battery_shutdown(void),
    apx_buttons_shutdown(void), apx_display_shutdown(void), apx_sd_shutdown(void);

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t length) {
    static const uint32_t nibble[16] = {0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
                                        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
    crc = ~crc;
    while (length--) { crc ^= *data++; crc = nibble[crc & 15] ^ (crc >> 4); crc = nibble[crc & 15] ^ (crc >> 4); }
    return ~crc;
}

struct loaded { struct header h; struct window windows[MAX_WINDOWS]; struct segment segments[MAX_SEGMENTS]; };

static int read_at(FIL *file, uint32_t offset, void *buffer, uint32_t length) {
    UINT got = 0;
    if (f_lseek(file, offset) != FR_OK || f_read(file, buffer, length, &got) != FR_OK || got != length) return APX_APP_IO;
    return APX_APP_OK;
}
static int load_header(FIL *file, struct loaded *l) {
    if (read_at(file, 0, &l->h, sizeof(l->h))) return APX_APP_IO;
    const struct header *h = &l->h;
    if (h->magic != APX_APP_MAGIC || h->version != 1 || !h->window_count || h->window_count > MAX_WINDOWS ||
        !h->segment_count || h->segment_count > MAX_SEGMENTS ||
        h->header_bytes != sizeof(*h) + h->window_count * sizeof(struct window) + h->segment_count * sizeof(struct segment))
        return APX_APP_FORMAT;
    if (read_at(file, sizeof(*h), l->windows, h->window_count * sizeof(struct window)) ||
        read_at(file, sizeof(*h) + h->window_count * sizeof(struct window), l->segments, h->segment_count * sizeof(struct segment)))
        return APX_APP_IO;
    struct header copy = *h; copy.header_crc = 0;
    uint32_t crc = crc32_update(0, (const uint8_t *)&copy, sizeof(copy));
    crc = crc32_update(crc, (const uint8_t *)l->windows, h->window_count * sizeof(struct window));
    crc = crc32_update(crc, (const uint8_t *)l->segments, h->segment_count * sizeof(struct segment));
    if (crc != h->header_crc) return APX_APP_FORMAT;
    for (uint32_t i = 0; i < h->window_count; ++i) {
        const struct window *w = &l->windows[i];
        if (w->base < CLAIM_START || w->base >= CLAIM_END || !w->length || w->length > CLAIM_END - w->base || (w->base | w->length) & 3)
            return APX_APP_FORMAT;
        if (i && w->base < l->windows[i - 1].base + l->windows[i - 1].length) return APX_APP_FORMAT; /* ascending, disjoint */
    }
    int entry_ok = 0;
    for (uint32_t i = 0; i < h->segment_count; ++i) {
        const struct segment *s = &l->segments[i];
        int inside = 0;
        for (uint32_t w = 0; w < h->window_count; ++w)
            if (s->address >= l->windows[w].base && s->bytes <= s->memory_bytes &&
                s->memory_bytes <= l->windows[w].base + l->windows[w].length - s->address) inside = 1;
        if (!inside || (i && s->address < l->segments[i - 1].address + l->segments[i - 1].memory_bytes)) return APX_APP_FORMAT;
        if (h->entry >= s->address && h->entry < s->address + s->bytes) entry_ok = 1;
    }
    if (!entry_ok || h->entry & 3) return APX_APP_FORMAT;
    if (strncmp(h->board, APX_BOARD_ID, sizeof(h->board))) return APX_APP_BOARD;
    return APX_APP_OK;
}

int apx_app_check(const char *path, struct apx_app_info *info) {
    if (!apx_storage_volume() && apx_storage_mount() != FR_OK) return APX_APP_IO;
    static FIL file;
    static struct loaded l;
    if (f_open(&file, path, FA_READ) != FR_OK) return APX_APP_IO;
    int e = load_header(&file, &l);
    f_close(&file);
    if (e) return e;
    if (info) {
        info->entry = l.h.entry; info->window_count = l.h.window_count; info->segment_count = l.h.segment_count;
        info->image_bytes = 0;
        for (uint32_t i = 0; i < l.h.segment_count; ++i) info->image_bytes += l.segments[i].bytes;
        memcpy(info->board, l.h.board, sizeof(info->board)); info->board[sizeof(info->board) - 1] = 0;
        memcpy(info->build_id, l.h.build_id, sizeof(info->build_id)); info->build_id[sizeof(info->build_id) - 1] = 0;
    }
    return APX_APP_OK;
}

/* The running image's footprint: everything it may touch until the trampoline runs. */
static unsigned footprint(struct range *r) {
    unsigned n = 0;
    if ((uintptr_t)__app_window_end > (uintptr_t)__app_window_start) {
        r[n++] = (struct range){(uintptr_t)__app_window_start, (uintptr_t)__app_window_end};
        return n;
    }
    r[n++] = (struct range){APX_RUNTIME_BASE, APX_RUNTIME_END};
    r[n++] = (struct range){(uintptr_t)__stack_bottom, (uintptr_t)__stack_top};
    if ((uintptr_t)__display_dma_end > (uintptr_t)__display_dma_start) r[n++] = (struct range){(uintptr_t)__display_dma_start, (uintptr_t)__display_dma_end};
    if ((uintptr_t)__extra_ram_end > (uintptr_t)__extra_ram_start) r[n++] = (struct range){(uintptr_t)__extra_ram_start, (uintptr_t)__extra_ram_end};
    if ((uintptr_t)__large_buffer_end > (uintptr_t)__large_buffer_start) r[n++] = (struct range){(uintptr_t)__large_buffer_start, (uintptr_t)__large_buffer_end};
    if ((uintptr_t)__codec_ram_used_end > 0x022e0000u) r[n++] = (struct range){0x022e0000u, (uintptr_t)__codec_ram_used_end};
    /* sort, so the walk below can find the next boundary */
    for (unsigned i = 1; i < n; ++i)
        for (unsigned j = i; j && r[j].start < r[j - 1].start; --j) { struct range t = r[j]; r[j] = r[j - 1]; r[j - 1] = t; }
    return n;
}

struct jobs {
    uint32_t zero_count; uint32_t zero[MAX_JOBS][2];
    uint32_t copy_count; uint32_t copy[MAX_JOBS][3];
};
static struct jobs plan __attribute__((section(".extra_bss"))); /* built here, laid out at JOBS_ADDRESS just before the jump */

int apx_app_launch(const char *path) {
    if (!apx_storage_volume() && apx_storage_mount() != FR_OK) return APX_APP_IO;
    static FIL file;
    static struct loaded l;
    if (f_open(&file, path, FA_READ) != FR_OK) return APX_APP_IO;
    int e = load_header(&file, &l);
    if (e) { f_close(&file); return e; }
    if ((uintptr_t)(apx_app_trampoline_end - apx_app_trampoline_start) > 4096u) { f_close(&file); return APX_APP_STAGING; }

    struct range p[MAX_PROTECTED];
    unsigned pn = footprint(p);
    uint32_t crc[MAX_SEGMENTS] = {0};
    uintptr_t stage = STAGE_START;
    plan.zero_count = plan.copy_count = 0;
    printf("app: %s, entry %#lx, %lu windows, %lu segments\n", path, (unsigned long)l.h.entry,
           (unsigned long)l.h.window_count, (unsigned long)l.h.segment_count);

    for (uint32_t w = 0; w < l.h.window_count && !e; ++w) {
        uintptr_t x = l.windows[w].base, end = l.windows[w].base + l.windows[w].length;
        while (x < end && !e) {
            /* [x, piece) is either wholly inside or wholly outside the footprint */
            int inside = 0;
            uintptr_t piece = end;
            for (unsigned i = 0; i < pn; ++i) {
                if (x >= p[i].start && x < p[i].end) { inside = 1; piece = p[i].end < end ? p[i].end : end; break; }
                if (p[i].start > x && p[i].start < piece) piece = p[i].start;
            }
            if (inside) {
                if (plan.zero_count == MAX_JOBS) { e = APX_APP_STAGING; break; }
                plan.zero[plan.zero_count][0] = x; plan.zero[plan.zero_count][1] = piece - x; ++plan.zero_count;
            } else {
                memset((void *)x, 0, piece - x);
            }
            for (uint32_t s = 0; s < l.h.segment_count && !e; ++s) {
                uintptr_t a = l.segments[s].address, b = a + l.segments[s].bytes;
                uintptr_t from = a > x ? a : x, to = b < piece ? b : piece;
                if (from >= to) continue;
                uint32_t length = to - from, offset = l.segments[s].offset + (from - a);
                uint8_t *destination;
                if (inside) {
                    if (length > STAGE_END - stage || plan.copy_count == MAX_JOBS) { e = APX_APP_STAGING; break; }
                    destination = (uint8_t *)stage;
                    plan.copy[plan.copy_count][0] = from; plan.copy[plan.copy_count][1] = stage; plan.copy[plan.copy_count][2] = length;
                    ++plan.copy_count; stage += (length + 3u) & ~3u;
                } else {
                    destination = (uint8_t *)from;
                }
                for (uint32_t done = 0; done < length && !e;) {
                    uint32_t count = length - done > 32768u ? 32768u : length - done;
                    if (read_at(&file, offset + done, destination + done, count)) e = APX_APP_IO;
                    else crc[s] = crc32_update(crc[s], destination + done, count);
                    done += count;
                    apx_maintenance();
                }
            }
            x = piece;
        }
    }
    f_close(&file);
    for (uint32_t s = 0; s < l.h.segment_count && !e; ++s)
        if (crc[s] != l.segments[s].crc) e = APX_APP_CRC;
    if (e) { printf("app: launch failed (%d)\n", e); return e; }
    printf("app: %lu bytes staged, %lu zero and %lu copy jobs; starting %s\n", (unsigned long)(stage - STAGE_START),
           (unsigned long)plan.zero_count, (unsigned long)plan.copy_count, l.h.build_id);

    /* Hand-off, as apx_bootrom() does for the ROM: no watchdog, vendor exception slots, peripherals off, USB detached so the host sees the
     * new image enumerate, the loader's clock. The card is synced and released first. */
    apx_storage_unmount();
    apx_watchdog_stop();
    apx_delay_ms(100); /* let the host collect the last log lines */
    apx_exception_restore();
    apx_printer_shutdown(); apx_camera_shutdown(); apx_mic_shutdown(); apx_audio_shutdown(); apx_jpeg_shutdown();
    apx_uart_shutdown(); apx_spi_shutdown(); apx_battery_shutdown(); apx_buttons_shutdown();
    apx_display_shutdown(); apx_sd_shutdown();
    apx_spr_write(0xa004, apx_spr_read(0xa004) & ~0x40u);
    apx_delay_ms(100);
    apx_clock_restore();

    /* Job table and trampoline into the scratch area, written back to DDR, and no stale instruction lines over it. */
    uint32_t *table = (uint32_t *)JOBS_ADDRESS;
    *table++ = plan.zero_count;
    memcpy(table, plan.zero, plan.zero_count * 8u); table += plan.zero_count * 2u;
    *table++ = plan.copy_count;
    memcpy(table, plan.copy, plan.copy_count * 12u);
    memcpy((void *)TRAMPOLINE_ADDRESS, apx_app_trampoline_start, (size_t)(apx_app_trampoline_end - apx_app_trampoline_start));
    apx_cache_flush_range((const void *)STAGE_START, (const void *)(TRAMPOLINE_ADDRESS + 4096u));
    if (apx_spr_read(0x2000) & 1) { apx_spr_write(0x2000, apx_spr_read(0x2000) & ~1u); apx_spr_write(0x2008, 0); apx_spr_write(0x2000, apx_spr_read(0x2000) | 1u); }
    void (*trampoline)(const void *, uint32_t, uint32_t) = (void (*)(const void *, uint32_t, uint32_t))TRAMPOLINE_ADDRESS;
    trampoline((const void *)JOBS_ADDRESS, apx_boot_context[0], l.h.entry);
    for (;;) {}
}
