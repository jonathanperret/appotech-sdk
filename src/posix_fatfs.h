/* Shared by src/posix_fatfs.c and src/posix_dir.c (internal; apps use the POSIX names). */
#ifndef APPOTECH_POSIX_FATFS_H
#define APPOTECH_POSIX_FATFS_H
#include <stddef.h>
#define APX_POSIX_PATH_MAX 512
int apx_posix_resolve(const char *path,char *out,size_t capacity);
int apx_posix_mount(void);
/* Directory handles for posix_dir.c, which cannot see FatFs's DIR type: open returns an opaque handle or NULL (errno set);
 * next fills name and is_dir, returns 1 for an entry, 0 at the end, -1 on error. */
void *apx_posix_dir_open(const char *path);
int apx_posix_dir_next(void *handle,char *name,size_t capacity,int *is_dir);
int apx_posix_dir_rewind(void *handle);
int apx_posix_dir_close(void *handle);
#endif
