/* opendir/readdir/closedir over FatFs (src/posix_fatfs.c), using picolibc's <dirent.h> types. Kept apart from posix_fatfs.c
 * because FatFs's <ff.h> defines its own DIR. picolibc's DIR has no handle field for us, so the FatFs handle lives in its fd slot
 * (pointers are 32-bit here) and the entry in its dirent. */
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "posix_fatfs.h"
_Static_assert(sizeof(int)==sizeof(void *),"DIR.fd holds the FatFs directory handle");
DIR *opendir(const char *path) {
    DIR *d=malloc(sizeof(*d));
    if(!d) { errno=ENOMEM;return NULL; }
    void *h=apx_posix_dir_open(path);
    if(!h) { free(d);return NULL; }
    memset(d,0,sizeof(*d));d->fd=(int)(intptr_t)h;
    return d;
}
struct dirent *readdir(DIR *d) {
    int is_dir=0;
    int r=apx_posix_dir_next((void *)(intptr_t)d->fd,d->dirent.d_name,sizeof(d->dirent.d_name),&is_dir);
    if(r<=0)return NULL; /* end: errno unchanged; error: errno set */
    d->dirent.d_ino=(ino_t)++d->count;d->dirent.d_type=is_dir?DT_DIR:DT_REG;
    return &d->dirent;
}
void rewinddir(DIR *d) { apx_posix_dir_rewind((void *)(intptr_t)d->fd);d->count=0; }
int closedir(DIR *d) {
    if(!d) { errno=EBADF;return -1; }
    int r=apx_posix_dir_close((void *)(intptr_t)d->fd);free(d);
    return r;
}
