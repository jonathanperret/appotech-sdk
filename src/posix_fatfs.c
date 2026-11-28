/* POSIX file layer over FatFs, so plain fopen(), libstdc++ <fstream>, SDL_IOStream and ported code (stat/mkdir/opendir) work.
 * These are the system calls picolibc's libc.a leaves unresolved. Single volume "0:", single cooperative task, no locking.
 *
 * Paths: "/a/b" and "0:/a/b" are absolute; anything else is relative to the current directory (chdir/getcwd here, not FatFs's
 * own, so FF_FS_RPATH stays 1). Every path reaches FatFs as an absolute, normalised "0:/a/b". The card is mounted on first use.
 * fds 0..2 are the SDK console (the USB log ring, src/runtime.c): writes land in the log, reads return end of file.
 * Directory streams live in src/posix_dir.c: picolibc's <dirent.h> and FatFs's <ff.h> both define DIR. */
#include <appotech/storage.h>
#include <appotech/soc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>
#include "posix_fatfs.h"

#define APX_POSIX_FIRST_FD 3
#define APX_POSIX_MAX_FDS 16
struct apx_fd { FIL *file; unsigned append; char *path; };
static struct apx_fd fds[APX_POSIX_MAX_FDS];
static char cwd[APX_POSIX_PATH_MAX]="/";

int apx_posix_error(FRESULT r) {
    switch(r) {
    case FR_OK:return 0;
    case FR_NO_FILE:case FR_NO_PATH:errno=ENOENT;break;
    case FR_EXIST:errno=EEXIST;break;
    case FR_DENIED:errno=EACCES;break;
    case FR_NOT_ENOUGH_CORE:errno=ENOMEM;break;
    case FR_NOT_READY:case FR_NOT_ENABLED:case FR_NO_FILESYSTEM:errno=ENODEV;break;
    case FR_TOO_MANY_OPEN_FILES:errno=EMFILE;break;
    case FR_LOCKED:errno=EBUSY;break;
    case FR_INVALID_NAME:case FR_INVALID_PARAMETER:case FR_INVALID_DRIVE:errno=EINVAL;break;
    case FR_WRITE_PROTECTED:errno=EROFS;break;
    default:errno=EIO;break;
    }
    return -1;
}
int apx_posix_mount(void) {
    if(apx_storage_volume())return 0;
    return apx_posix_error(apx_storage_mount());
}
/* Join with cwd and normalise into out as "0:/a/b" (root: "0:/"). Returns 0, or -1 with errno. */
int apx_posix_resolve(const char *path,char *out,size_t capacity) {
    if(!path) { errno=EFAULT;return -1; }
    if(!*path) { errno=ENOENT;return -1; }
    if(path[0]=='0'&&path[1]==':')path+=2;
    char joined[2*APX_POSIX_PATH_MAX];
    size_t n=strlen(path);
    if(path[0]=='/'||path[0]=='\\') {
        if(n>=sizeof(joined)) { errno=ENAMETOOLONG;return -1; }
        memcpy(joined,path,n+1);
    } else {
        size_t c=strlen(cwd);
        if(c+1+n>=sizeof(joined)) { errno=ENAMETOOLONG;return -1; }
        memcpy(joined,cwd,c);joined[c]='/';memcpy(joined+c+1,path,n+1);
    }
    if(capacity<4) { errno=ENAMETOOLONG;return -1; }
    size_t o=2;out[0]='0';out[1]=':';
    for(char *p=joined;;) {
        while(*p=='/'||*p=='\\')++p;
        if(!*p)break;
        char *start=p;while(*p&&*p!='/'&&*p!='\\')++p;
        size_t len=(size_t)(p-start);
        if(len==1&&start[0]=='.')continue;
        if(len==2&&start[0]=='.'&&start[1]=='.') { while(o>2&&out[o-1]!='/')--o;if(o>2)--o;continue; }
        if(o+1+len>=capacity) { errno=ENAMETOOLONG;return -1; }
        out[o++]='/';memcpy(out+o,start,len);o+=len;
    }
    if(o==2)out[o++]='/';
    out[o]=0;return 0;
}
static struct apx_fd *lookup(int fd) {
    if(fd<APX_POSIX_FIRST_FD||fd>=APX_POSIX_FIRST_FD+APX_POSIX_MAX_FDS||!fds[fd-APX_POSIX_FIRST_FD].file) { errno=EBADF;return NULL; }
    return &fds[fd-APX_POSIX_FIRST_FD];
}
int open(const char *path,int flags,...) {
    char full[APX_POSIX_PATH_MAX];
    if(apx_posix_resolve(path,full,sizeof(full))||apx_posix_mount())return -1;
    int slot=0;while(slot<APX_POSIX_MAX_FDS&&fds[slot].file)++slot;
    if(slot==APX_POSIX_MAX_FDS) { errno=EMFILE;return -1; }
    BYTE mode=0;
    switch(flags&O_ACCMODE) {
    case O_RDONLY:mode=FA_READ;break;
    case O_WRONLY:mode=FA_WRITE;break;
    case O_RDWR:mode=FA_READ|FA_WRITE;break;
    default:errno=EINVAL;return -1;
    }
    if(flags&O_CREAT)mode|=(flags&O_EXCL)?FA_CREATE_NEW:(flags&O_TRUNC)?FA_CREATE_ALWAYS:FA_OPEN_ALWAYS;
    else if(flags&O_TRUNC) {
        if(!(mode&FA_WRITE)) { errno=EINVAL;return -1; }
        FILINFO info;FRESULT r=f_stat(full,&info);if(r)return apx_posix_error(r);
        mode|=FA_CREATE_ALWAYS;
    }
    FILINFO info;
    if(!(flags&O_CREAT)&&strcmp(full,"0:/")&&f_stat(full,&info)==FR_OK&&(info.fattrib&AM_DIR)) { errno=EISDIR;return -1; }
    FIL *file=malloc(sizeof(*file));
    size_t plen=strlen(full)+1;char *copy=malloc(plen);
    if(!file||!copy) { free(file);free(copy);errno=ENOMEM;return -1; }
    FRESULT r=f_open(file,full,mode);
    if(r) { free(file);free(copy);return apx_posix_error(r); }
    memcpy(copy,full,plen);
    fds[slot]=(struct apx_fd){file,(flags&O_APPEND)!=0,copy};
    return slot+APX_POSIX_FIRST_FD;
}
int close(int fd) {
    if(fd>=0&&fd<APX_POSIX_FIRST_FD)return 0;
    struct apx_fd *f=lookup(fd);if(!f)return -1;
    FRESULT r=f_close(f->file);free(f->file);free(f->path);*f=(struct apx_fd){0};
    return apx_posix_error(r);
}
ssize_t read(int fd,void *buffer,size_t size) {
    if(fd>=0&&fd<APX_POSIX_FIRST_FD)return 0;
    struct apx_fd *f=lookup(fd);if(!f)return -1;
    apx_maintenance(); /* long loads (projects, fonts) keep the watchdog, USB and SD serviced */
    UINT got=0;FRESULT r=f_read(f->file,buffer,size>0x7fffffffu?0x7fffffffu:(UINT)size,&got);
    return r?apx_posix_error(r):(ssize_t)got;
}
ssize_t write(int fd,const void *buffer,size_t size) {
    if(fd>=0&&fd<APX_POSIX_FIRST_FD) {
        const char *p=buffer;for(size_t i=0;i<size;++i)fputc(p[i],stdout);
        return (ssize_t)size;
    }
    struct apx_fd *f=lookup(fd);if(!f)return -1;
    apx_maintenance();
    FRESULT r=FR_OK;
    if(f->append)r=f_lseek(f->file,f_size(f->file));
    UINT put=0;
    if(!r)r=f_write(f->file,buffer,size>0x7fffffffu?0x7fffffffu:(UINT)size,&put);
    if(r)return apx_posix_error(r);
    if(put<size&&!put) { errno=ENOSPC;return -1; }
    return (ssize_t)put;
}
off_t lseek(int fd,off_t offset,int whence) {
    if(fd>=0&&fd<APX_POSIX_FIRST_FD) { errno=ESPIPE;return -1; }
    struct apx_fd *f=lookup(fd);if(!f)return -1;
    int64_t base=whence==SEEK_SET?0:whence==SEEK_CUR?(int64_t)f_tell(f->file):whence==SEEK_END?(int64_t)f_size(f->file):-1;
    if(base<0) { errno=EINVAL;return -1; }
    int64_t target=base+offset;
    if(target<0) { errno=EINVAL;return -1; }
    FRESULT r=f_lseek(f->file,(FSIZE_t)target);if(r)return apx_posix_error(r);
    /* FatFs clamps a seek past the end of a read-only file; POSIX allows it, so only report what FatFs reached. */
    return (off_t)f_tell(f->file);
}
static void fill_stat(struct stat *st,const FILINFO *info) {
    memset(st,0,sizeof(*st));
    st->st_mode=(info->fattrib&AM_DIR)?(S_IFDIR|0777):(S_IFREG|((info->fattrib&AM_RDO)?0444:0666));
    st->st_nlink=1;st->st_size=(off_t)info->fsize;st->st_blksize=512;st->st_blocks=(blkcnt_t)((info->fsize+511)/512);
    struct tm tm={.tm_year=(info->fdate>>9)+80,.tm_mon=((info->fdate>>5)&15)-1,.tm_mday=info->fdate&31,
                  .tm_hour=info->ftime>>11,.tm_min=(info->ftime>>5)&63,.tm_sec=(info->ftime&31)*2};
    time_t t=mktime(&tm);
    st->st_mtim.tv_sec=st->st_atim.tv_sec=st->st_ctim.tv_sec=t==(time_t)-1?0:t;
}
int stat(const char *path,struct stat *st) {
    char full[APX_POSIX_PATH_MAX];
    if(apx_posix_resolve(path,full,sizeof(full))||apx_posix_mount())return -1;
    if(!strcmp(full,"0:/")) { memset(st,0,sizeof(*st));st->st_mode=S_IFDIR|0777;st->st_nlink=1;return 0; }
    FILINFO info;FRESULT r=f_stat(full,&info);if(r)return apx_posix_error(r);
    fill_stat(st,&info);return 0;
}
int lstat(const char *path,struct stat *st) { return stat(path,st); }
int fstat(int fd,struct stat *st) {
    if(fd>=0&&fd<APX_POSIX_FIRST_FD) { memset(st,0,sizeof(*st));st->st_mode=S_IFCHR|0666;return 0; }
    struct apx_fd *f=lookup(fd);if(!f)return -1;
    FILINFO info;
    if(f_stat(f->path,&info)!=FR_OK) { memset(&info,0,sizeof(info)); }
    fill_stat(st,&info);
    st->st_mode=S_IFREG|0666;st->st_size=(off_t)f_size(f->file); /* the open handle knows the live size */
    return 0;
}
int isatty(int fd) {
    if(fd>=0&&fd<APX_POSIX_FIRST_FD)return 1;
    if(lookup(fd))errno=ENOTTY;
    return 0;
}
int access(const char *path,int mode) {
    struct stat st;if(stat(path,&st))return -1;
    if((mode&W_OK)&&!(st.st_mode&0200)) { errno=EACCES;return -1; }
    return 0;
}
int unlink(const char *path) {
    char full[APX_POSIX_PATH_MAX];
    if(apx_posix_resolve(path,full,sizeof(full))||apx_posix_mount())return -1;
    FILINFO info;FRESULT r=f_stat(full,&info);if(r)return apx_posix_error(r);
    if(info.fattrib&AM_DIR) { errno=EISDIR;return -1; }
    return apx_posix_error(f_unlink(full));
}
int rmdir(const char *path) {
    char full[APX_POSIX_PATH_MAX];
    if(apx_posix_resolve(path,full,sizeof(full))||apx_posix_mount())return -1;
    if(!strcmp(full,"0:/")) { errno=EBUSY;return -1; }
    FILINFO info;FRESULT r=f_stat(full,&info);if(r)return apx_posix_error(r);
    if(!(info.fattrib&AM_DIR)) { errno=ENOTDIR;return -1; }
    r=f_unlink(full);
    if(r==FR_DENIED) { errno=ENOTEMPTY;return -1; }
    return apx_posix_error(r);
}
int mkdir(const char *path,mode_t mode) {
    (void)mode;char full[APX_POSIX_PATH_MAX];
    if(apx_posix_resolve(path,full,sizeof(full))||apx_posix_mount())return -1;
    if(!strcmp(full,"0:/")) { errno=EEXIST;return -1; }
    return apx_posix_error(f_mkdir(full));
}
int rename(const char *from,const char *to) {
    char a[APX_POSIX_PATH_MAX],b[APX_POSIX_PATH_MAX];
    if(apx_posix_resolve(from,a,sizeof(a))||apx_posix_resolve(to,b,sizeof(b))||apx_posix_mount())return -1;
    if(!strcmp(a,b))return 0;
    FILINFO info;
    if(f_stat(b,&info)==FR_OK) { /* POSIX rename replaces an existing file */
        if(info.fattrib&AM_DIR) { errno=EISDIR;return -1; }
        FRESULT r=f_unlink(b);if(r)return apx_posix_error(r);
    }
    /* FatFs wants the destination without the drive prefix. */
    return apx_posix_error(f_rename(a,b+2));
}
int chdir(const char *path) {
    char full[APX_POSIX_PATH_MAX];
    if(apx_posix_resolve(path,full,sizeof(full))||apx_posix_mount())return -1;
    if(strcmp(full,"0:/")) {
        FILINFO info;FRESULT r=f_stat(full,&info);if(r)return apx_posix_error(r);
        if(!(info.fattrib&AM_DIR)) { errno=ENOTDIR;return -1; }
    }
    strcpy(cwd,full+2);return 0;
}
char *getcwd(char *buffer,size_t size) {
    size_t n=strlen(cwd)+1;
    if(!buffer) { buffer=malloc(size>n?size:n);if(!buffer) { errno=ENOMEM;return NULL; } size=size>n?size:n; }
    if(size<n) { errno=ERANGE;return NULL; }
    memcpy(buffer,cwd,n);return buffer;
}
int ftruncate(int fd,off_t length) {
    struct apx_fd *f=lookup(fd);if(!f)return -1;
    if(length<0) { errno=EINVAL;return -1; }
    FSIZE_t keep=f_tell(f->file);
    if((FSIZE_t)length>f_size(f->file)) { errno=EINVAL;return -1; } /* growing is not supported by FatFs truncate */
    FRESULT r=f_lseek(f->file,(FSIZE_t)length);if(!r)r=f_truncate(f->file);
    if(!r)r=f_lseek(f->file,keep>(FSIZE_t)length?(FSIZE_t)length:keep);
    return apx_posix_error(r);
}
int fsync(int fd) {
    if(fd>=0&&fd<APX_POSIX_FIRST_FD)return 0;
    struct apx_fd *f=lookup(fd);if(!f)return -1;
    return apx_posix_error(f_sync(f->file));
}
/* Time: there is no RTC (FF_FS_NORTC). The wall clock starts at the FatFs default date and advances with the 32.768 kHz tick; the
 * 64-bit extension below is valid as long as apx_ticks() is read at least every 0.5 s, which the SDK's pumps do. */
static uint64_t ticks64(void) {
    static uint32_t last;static uint64_t high;
    uint32_t now=apx_ticks();
    if(now<last)high+=(uint64_t)1<<32;
    last=now;return high|now;
}
#define APX_EPOCH_2026 1767225600LL /* 2026-01-01T00:00:00Z, FF_NORTC_YEAR */
int clock_gettime(clockid_t clock,struct timespec *ts) {
    uint64_t t=ticks64();
    ts->tv_sec=(time_t)(t>>15);ts->tv_nsec=(long)(((t&32767u)*1000000000ull)>>15);
    if(clock==CLOCK_REALTIME)ts->tv_sec+=APX_EPOCH_2026;
    return 0;
}
int gettimeofday(struct timeval *restrict tv,void *restrict tz) {
    (void)tz;struct timespec ts;clock_gettime(CLOCK_REALTIME,&ts);
    if(tv) { tv->tv_sec=ts.tv_sec;tv->tv_usec=ts.tv_nsec/1000; }
    return 0;
}
clock_t times(struct tms *buffer) {
    clock_t now=(clock_t)(ticks64()*CLOCKS_PER_SEC>>15);
    if(buffer)*buffer=(struct tms){.tms_utime=now};
    return now;
}
/* No RTC and FatFs is built without f_utime (FF_USE_CHMOD 0): accept the call for an existing file and change nothing. */
int utime(const char *path,const struct utimbuf *times) {
    (void)times;struct stat st;
    return stat(path,&st);
}
/* No hardware random source is known on this chip: seed from the free-running tick and the CPU's timing jitter, mixed with xorshift.
 * Good enough for rand() seeds and std::random_device in games; not cryptographic. */
int getentropy(void *buffer,size_t length) {
    if(length>256) { errno=EIO;return -1; }
    static uint64_t state;
    unsigned char *out=buffer;
    for(size_t i=0;i<length;++i) {
        state^=ticks64()*0x9e3779b97f4a7c15ull+i;
        state^=state<<13;state^=state>>7;state^=state<<17;
        out[i]=(unsigned char)(state>>32);
    }
    return 0;
}
/* Directory handles for src/posix_dir.c (FatFs DIR plus the path for rewinddir). */
struct apx_dir_handle { DIR dir; char path[APX_POSIX_PATH_MAX]; struct apx_dir_handle *next; };
static struct apx_dir_handle *open_dirs; /* for apx_posix_close_all */
void *apx_posix_dir_open(const char *path) {
    struct apx_dir_handle *h=malloc(sizeof(*h));
    if(!h) { errno=ENOMEM;return NULL; }
    if(apx_posix_resolve(path,h->path,sizeof(h->path))||apx_posix_mount()) { free(h);return NULL; }
    FRESULT r=f_opendir(&h->dir,h->path);
    if(r) {
        FILINFO info;
        int not_dir=r==FR_NO_PATH&&f_stat(h->path,&info)==FR_OK&&!(info.fattrib&AM_DIR);
        free(h);
        if(not_dir)errno=ENOTDIR;else apx_posix_error(r);
        return NULL;
    }
    h->next=open_dirs;open_dirs=h;
    return h;
}
int apx_posix_dir_next(void *handle,char *name,size_t capacity,int *is_dir) {
    struct apx_dir_handle *h=handle;FILINFO info;
    FRESULT r=f_readdir(&h->dir,&info);if(r)return apx_posix_error(r);
    if(!info.fname[0])return 0;
    size_t n=strlen(info.fname);if(n>=capacity)n=capacity-1;
    memcpy(name,info.fname,n);name[n]=0;*is_dir=(info.fattrib&AM_DIR)!=0;
    return 1;
}
int apx_posix_dir_rewind(void *handle) { return apx_posix_error(f_readdir(&((struct apx_dir_handle *)handle)->dir,NULL)); }
int apx_posix_dir_close(void *handle) {
    struct apx_dir_handle *h=handle;
    for(struct apx_dir_handle **p=&open_dirs;*p;p=&(*p)->next) if(*p==h) { *p=h->next;break; }
    FRESULT r=f_closedir(&h->dir);free(h);
    return apx_posix_error(r);
}
/* Called from _exit (src/runtime.c): close every file and directory the program left open, so the volume can be unmounted (a BootROM
 * hand-back refuses a card with open handles). */
void apx_posix_close_all(void);
void apx_posix_close_all(void) {
    for(int fd=APX_POSIX_FIRST_FD;fd<APX_POSIX_FIRST_FD+APX_POSIX_MAX_FDS;++fd) if(fds[fd-APX_POSIX_FIRST_FD].file) close(fd);
    while(open_dirs) apx_posix_dir_close(open_dirs);
    apx_storage_sync();
}
