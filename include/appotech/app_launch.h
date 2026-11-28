#ifndef APPOTECH_APP_LAUNCH_H
#define APPOTECH_APP_LAUNCH_H
#include <stdint.h>
#include <appotech/cdefs.h>
APX_BEGIN_DECLS
/* Launch another SDK image from the SD card: a .apx file written by tools/pack_app.py from a build's manifest (any layout, including
 * LAYOUT=large). The running image may be overwritten: the new image's bytes that land on the caller's own code, data, stack and buffers
 * are staged in the free DDR below 0x02080000 and moved by a small trampoline after the peripherals are shut down, like a BootROM
 * hand-off (USB disconnects and the new image enumerates again; the clock returns to the loader's 96 MHz). Every reserved window of the
 * new image is cleared, so it starts exactly as after apxtool sdk launch. Mount the card first (or let the POSIX layer do it). */
enum apx_app_error {
    APX_APP_OK = 0,
    APX_APP_IO = -1,       /* the file could not be opened or read */
    APX_APP_FORMAT = -2,   /* not a version 1 .apx, or a window/segment/entry outside the claimable DDR */
    APX_APP_BOARD = -3,    /* built for another board */
    APX_APP_CRC = -4,      /* a segment's CRC-32 does not match */
    APX_APP_STAGING = -5   /* the bytes overlapping the running image exceed the staging area */
};
struct apx_app_info {
    uint32_t entry, window_count, segment_count, image_bytes;
    char board[32], build_id[24];
};
/* Read and validate the header (not the segment CRCs). Returns APX_APP_OK and fills info. */
int apx_app_check(const char *path, struct apx_app_info *info);
/* Load and start the image. Returns only on failure (an enum apx_app_error); the caller keeps running then. On a CRC failure parts of
 * the free DDR were already written, but nothing the caller uses. */
int apx_app_launch(const char *path);
APX_END_DECLS
#endif
