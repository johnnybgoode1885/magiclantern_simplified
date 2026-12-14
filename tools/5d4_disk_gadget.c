/* Linux peripheral port only. Export a private FAT snapshot to another host.
 * No camera access. Use explicit UDC, VID and PID. Never replace any gadget. */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define G "/sys/kernel/config/usb_gadget/ml5d4"
#define F "functions/mass_storage.0"
#define L F "/lun.0/"
#define C "configs/c.1"
#define LINK C "/mass_storage.0"
static int made, function, config, linked, bound, failed;
static int put(const char *key, const char *value)
{
    int f = open(key, O_WRONLY | O_CLOEXEC);
    if (f < 0) return -1;
    ssize_t n = write(f, value, strlen(value));
    int err = errno;
    if (close(f)) return -1;
    if (n == (ssize_t)strlen(value)) return 0;
    errno = n < 0 ? err : EIO;
    return -1;
}
#define TRY(x) do { if ((x)<0) { perror(#x); failed=1; goto cleanup; } } while(0)
#define UNDO(x) do { if ((x)<0) { perror(#x); failed=1; } } while(0)
static int valid_id(const char *id)
{
    return strlen(id)==6 && !strncmp(id,"0x",2) &&
        strspn(id+2,"0123456789abcdefABCDEF")==4 && strtoul(id,NULL,16)>0;
}
int main(int argc,char **argv)
{
    if ((argc != 5 && argc != 6) || (argc==6 && strcmp(argv[5],"--writable")) ||
        !valid_id(argv[2]) || !valid_id(argv[3]) || !isalnum((unsigned char)argv[1][0]) ||
        strspn(argv[1],"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-:") != strlen(argv[1]))
    {
        fprintf(stderr,"Usage: %s UDC 0xVVVV 0xPPPP local.img [--writable]\n",argv[0]);
        return 2;
    }
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals,SIGTERM);
    sigaddset(&signals,SIGINT);
    sigaddset(&signals,SIGHUP);
    int rw=argc==6, sig, fd=-1;
    struct stat st;
    unsigned char sector[512];
    char file[64];
    TRY(sigprocmask(SIG_BLOCK,&signals,NULL));
    TRY(lstat(argv[4],&st));
    if (!S_ISREG(st.st_mode)) { fprintf(stderr,"Expected a regular local image\n"); return 2; }
    TRY(fd=open(argv[4],(rw?O_RDWR:O_RDONLY)|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK));
    TRY(fstat(fd,&st));
    TRY(flock(fd,LOCK_EX|LOCK_NB));
    if (!S_ISREG(st.st_mode) || st.st_size%512 || st.st_size<4194304 ||
        pread(fd,sector,sizeof(sector),0)!=512 || sector[510]!=0x55 || sector[511]!=0xaa ||
        (memcmp(sector+54,"FAT",3) && memcmp(sector+82,"FAT",3)))
    { fprintf(stderr,"Expected a FAT snapshot of at least 4 MiB\n"); return 2; }
    snprintf(file,sizeof(file),"/proc/self/fd/%d",fd);
    TRY(mkdir(G,0700)); made=1;
    TRY(chdir(G));
    TRY(put("idVendor",argv[2]));
    TRY(put("idProduct",argv[3]));
    TRY(mkdir(C,0700)); config=1;
    TRY(mkdir(F,0700)); function=1;
    TRY(put(L "removable","1"));
    TRY(put(L "ro",rw?"0":"1"));
    TRY(put(L "file",file));
    TRY(symlink(G "/" F,LINK)); linked=1;
    TRY(put("UDC",argv[1])); bound=1;
    fprintf(stderr,"Serving %s image. Eject on the receiving computer before Ctrl-C.\n",rw?"writable":"read-only");
    if (sigwait(&signals,&sig)) failed=1;
cleanup:
    if (bound) UNDO(put("UDC","\n"));
    if (linked) UNDO(unlink(LINK));
    if (function) UNDO(rmdir(F));
    if (config) UNDO(rmdir(C));
    if (made) UNDO(rmdir(G));
    if (fd>=0 && rw) UNDO(fsync(fd));
    if (fd>=0) UNDO(close(fd));
    return failed;
}
