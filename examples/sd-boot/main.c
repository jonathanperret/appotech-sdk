/* SD-card launcher: lists the .APX files in 0:/APPS (made by tools/pack_app.py from any build, including LAYOUT=large images that overwrite this
 * launcher) and starts the chosen one with apx_app_launch(). Up/Left and Down/Right move, Shutter or Mode starts.
 * Hands-free: 0:/APPS/AUTOBOOT.TXT naming a file starts it after three seconds unless a key is pressed; the host can also write a path
 * into apx_sdboot_mailbox (apxtool debug write --raw <address of the symbol> <file>) and bump .request. */
#include <appotech/app_launch.h>
#include <appotech/buttons.h>
#include <appotech/debug.h>
#include <appotech/display.h>
#include <appotech/soc.h>
#include <appotech/storage.h>
#include <appotech/usb.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "../printer-camera-demo/font.h" /* digits and A-Z, five columns by seven rows */

#define MAX_APPS 12
#define ROW_H 16u
#define BLACK APX_RGB565(0, 0, 0)
#define WHITE 0xffffu
#define BLUE APX_RGB565(0, 70, 150)
#define GREY APX_RGB565(60, 60, 60)
#define RED APX_RGB565(160, 30, 30)

struct sdboot_mailbox { uint32_t magic, request, done; int32_t result; char path[64]; };
volatile struct sdboot_mailbox apx_sdboot_mailbox = {.magic = 0x544f4253u}; /* 'SBOT' */

static char names[MAX_APPS][40];
static int states[MAX_APPS];
static unsigned count, selected;
static uint16_t line[320 * ROW_H] __attribute__((section(".extra_bss"), aligned(32))); /* out of the 128 KiB runtime window */

static void service(void) { apx_debug_poll(); apx_buttons_poll(); apx_display_poll(); apx_maintenance(); }
static void display_wait(void) {
    while (apx_display_status() == APX_DISPLAY_INITIALIZING || apx_display_status() == APX_DISPLAY_BUSY) service();
}
static void text_row(unsigned row, const char *text, uint16_t fg, uint16_t bg) {
    unsigned w = apx_display_width(), y = row * ROW_H;
    if (y + ROW_H > apx_display_height()) return;
    display_wait();
    for (unsigned i = 0; i < w * ROW_H; ++i) line[i] = bg;
    for (unsigned x = 4; *text && x + 6 <= w; ++text, x += 6) {
        char c = (char)toupper((unsigned char)*text);
        const uint8_t *g = font[glyph(c)];
        for (unsigned yy = 0; yy < 14; ++yy)
            for (unsigned cx = 0; cx < 5; ++cx)
                if (g[cx] & (1u << (yy / 2))) line[(yy + 1) * w + x + cx] = fg;
    }
    apx_display_blit(0, y, w, ROW_H, line, w);
    display_wait();
}
static void draw(const char *footer) {
    display_wait();
    apx_display_fill(0, 0, apx_display_width(), apx_display_height(), BLACK);
    display_wait();
    text_row(0, "SD BOOT  APPS FOLDER", WHITE, BLUE);
    if (!apx_storage_volume()) text_row(2, "NO SD CARD", WHITE, RED);
    else if (!count) text_row(2, "NO APX FILES IN APPS", WHITE, GREY);
    for (unsigned i = 0; i < count; ++i) {
        char label[48];
        snprintf(label, sizeof(label), "%s%s", names[i], states[i] == APX_APP_OK ? "" : states[i] == APX_APP_BOARD ? " OTHER BOARD" : " BAD");
        text_row(2 + i, label, WHITE, i == selected ? BLUE : BLACK);
    }
    unsigned last = apx_display_height() / ROW_H - 1;
    text_row(last, footer, WHITE, GREY);
}
static void scan(void) {
    count = 0;
    if (!apx_storage_volume() && apx_storage_mount() != FR_OK) return;
    DIR dir;
    FILINFO info;
    if (f_opendir(&dir, "0:/APPS") != FR_OK) return;
    while (count < MAX_APPS && f_readdir(&dir, &info) == FR_OK && info.fname[0]) {
        size_t n = strlen(info.fname);
        if ((info.fattrib & AM_DIR) || n < 5 || n >= sizeof(names[0]) || strcasecmp(info.fname + n - 4, ".apx")) continue;
        memcpy(names[count], info.fname, n + 1);
        char path[64];
        snprintf(path, sizeof(path), "0:/APPS/%s", names[count]);
        states[count] = apx_app_check(path, NULL);
        printf("sd-boot: %s %s\n", path, states[count] == APX_APP_OK ? "ok" : "rejected");
        ++count;
    }
    f_closedir(&dir);
    if (selected >= count) selected = 0;
}
static int launch(const char *path) {
    char label[64];
    snprintf(label, sizeof(label), "STARTING %s", path + 8);
    draw(label);
    int e = apx_app_launch(path); /* returns only on failure */
    snprintf(label, sizeof(label), "ERROR %d", e);
    printf("sd-boot: %s failed: %d\n", path, e);
    draw(label);
    return e;
}
static void autoboot(void) {
    FILE *file = apx_fopen("0:/APPS/AUTOBOOT.TXT", "r");
    if (!file) return;
    char name[40] = {0};
    if (!fgets(name, sizeof(name), file)) name[0] = 0;
    fclose(file);
    name[strcspn(name, "\r\n")] = 0;
    if (!name[0]) return;
    char path[64], label[64];
    snprintf(path, sizeof(path), "0:/APPS/%s", name);
    for (unsigned second = 3; second; --second) {
        snprintf(label, sizeof(label), "AUTOBOOT %s IN %u", name, second);
        draw(label);
        uint32_t start = apx_ticks();
        while (apx_ticks() - start < 32768u) {
            service();
            struct apx_button_event event;
            if (apx_buttons_next(&event) && event.pressed) { draw("AUTOBOOT CANCELLED"); return; }
        }
    }
    launch(path);
}
int main(void) {
    apx_usb_init();
    apx_buttons_init();
    apx_display_init();
    display_wait();
    printf("sd-boot: mailbox at %p\n", (void *)&apx_sdboot_mailbox);
    scan();
    draw("SHUTTER  START");
    autoboot();
    for (;;) {
        service();
        if (apx_sdboot_mailbox.request != apx_sdboot_mailbox.done) {
            char path[64];
            memcpy(path, (const char *)apx_sdboot_mailbox.path, sizeof(path));
            path[sizeof(path) - 1] = 0;
            apx_sdboot_mailbox.result = launch(path);
            apx_sdboot_mailbox.done = apx_sdboot_mailbox.request;
        }
        struct apx_button_event event;
        if (!apx_buttons_next(&event) || !event.pressed) continue;
        if (event.pressed & (APX_BUTTON_UP | APX_BUTTON_LEFT)) selected = count ? (selected + count - 1) % count : 0;
        else if (event.pressed & (APX_BUTTON_DOWN | APX_BUTTON_RIGHT)) selected = count ? (selected + 1) % count : 0;
        else if ((event.pressed & (APX_BUTTON_SHUTTER | APX_BUTTON_MENU)) && count && states[selected] == APX_APP_OK) {
            char path[64];
            snprintf(path, sizeof(path), "0:/APPS/%s", names[selected]);
            launch(path);
        } else if (event.pressed & APX_BUTTON_MENU) scan();
        draw("SHUTTER  START");
    }
}
