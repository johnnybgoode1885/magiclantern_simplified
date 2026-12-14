/* Isolated QEMU initramfs only. No block devices passed to QEMU. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <linux/fs.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static void die(const char *where)
{
    perror(where);
    puts("USB DISK TEST FAILED");
    reboot(RB_POWER_OFF);
    _exit(1);
}
#define CHECK(expr) do { if (!(expr)) die(#expr); } while (0)

static void load(const char *name)
{
    int fd = open(name, O_RDONLY);
    CHECK(fd >= 0);
    CHECK(!syscall(SYS_finit_module, fd, "", 0));
    close(fd);
}
static int with_fuse, gadget, direct;
static const char *image = "/media.img";
static pid_t start_fuse(void)
{
    CHECK(!mount("proc", "/proc", "proc", 0, ""));
    CHECK(!chmod("/dev/fuse", 0666));
    CHECK(!chmod("/usr/bin/fusermount", 04755));
    CHECK(!chown("/camera", 1000, 1000));
    CHECK(!chown("/media.img", 1000, 1000));
    CHECK(!mkdir("/A:", 0755));
    CHECK(!rename("/media.img", "/A:/MEDIA.IMG"));
    image = "/camera/A/MEDIA.IMG";
    pid_t p = fork();
    CHECK(p >= 0);
    if (!p)
    {
        CHECK(!setgid(1000) && !setuid(1000));
        setenv("FUSE_LIBRARY_PATH", "/lib64/libfuse.so.2", 1);
        setenv("PATH", "/usr/bin:/bin", 1);
        setenv("PYTHONHOME", "/usr", 1);
        execl("/usr/bin/python3", "python3", "-u", "-B", "-S", "/guest_fuse.py", NULL);
        _exit(127);
    }
    for (int i = 0; i < 300; i++)
    {
        if (access("/camera", F_OK) && errno == EACCES) break;
        usleep(100000);
    }
    CHECK(access("/camera", F_OK) && errno == EACCES);
    pid_t test=fork();
    CHECK(test>=0);
    if (!test) {
        CHECK(!setgid(1000) && !setuid(1000));
        unsigned char bytes[512]={0};
        int f=open("/camera/dev/mem",O_RDONLY);
        CHECK(f>=0 && pread(f,bytes,3,1023)==3 && bytes[0]==255 && bytes[1]==0 && bytes[2]==1);
        CHECK(!close(f));
        f=open("/camera/dev/sensor",O_RDONLY);
        CHECK(f>=0 && read(f,bytes,sizeof(bytes)-1)>0 && strstr((char*)bytes,"1234"));
        CHECK(!close(f));
        CHECK(!access("/camera/dev/sda/MEDIA.IMG",R_OK));
        CHECK(access("/camera/dev/sdb",F_OK) && errno==ENOENT);
        puts("Guest POSIX sensor, memory snapshot and card alias passed");
        _exit(0);
    }
    int rc;
    CHECK(waitpid(test,&rc,0)==test && WIFEXITED(rc) && WEXITSTATUS(rc)==0);
    setenv("SUDO_UID", "1000", 1);
    setenv("SUDO_GID", "1000", 1);
    return p;
}

static char port[8] = "0";

#ifdef USB_TEST_EX
static void verify_exfat(void)
{
    pid_t child=fork();
    CHECK(child>=0);
    if(!child){execl("/fsck.exfat","fsck.exfat","-n",image,NULL);_exit(127);}
    int status=0;
    CHECK(waitpid(child,&status,0)==child && !status);
}
#endif
static pid_t drive(int rw)
{
    pid_t p = fork();
    CHECK(p >= 0);
    if (!p)
    {
        if (direct) {
            setenv("PYTHONHOME", "/usr", 1);
            execl("/usr/bin/python3", "python3", "-u", "-B", "-S", "/guest_disk.py", rw ? "1" : "0", NULL);
            _exit(127);
        }
        if (gadget) {
            execl("/gadget", "/gadget", "dummy_udc.0", "0x1234", "0xabcd", image,
                  rw ? "--writable" : NULL, NULL);
            _exit(127);
        }
#ifdef USB_TEST_DUAL
        execl("/disk", "/disk", port, image, "/second.img", rw ? "--writable" : NULL, NULL);
#else
        execl("/disk", "/disk", port, image, rw ? "--writable" : NULL, NULL);
#endif
        _exit(127);
    }
    /* devtmpfs may publish sda before the SCSI disk is ready to open. */
    int ro = -1, block = -1;
    for (int i = 0; i < 250 && block < 0; i++)
    {
        usleep(100000);
        block = open("/dev/sda", O_RDONLY);
    }
    CHECK(block >= 0 && !ioctl(block, BLKROGET, &ro) && ro == !rw);
    CHECK(!close(block));
#ifdef USB_TEST_EX
    CHECK(!mount("/dev/sda","/mnt","exfat",(rw?0:MS_RDONLY)|MS_NODEV|MS_NOEXEC|MS_NOSUID,""));
#else
    CHECK(!mount("/dev/sda", "/mnt", "vfat", (rw ? 0 : MS_RDONLY) | MS_NODEV |
                 MS_NOEXEC | MS_NOSUID, "iocharset=iso8859-1"));
#endif
#ifdef USB_TEST_DUAL
    block=-1;
    for (int i=0;i<250 && block<0;i++) { usleep(100000); block=open("/dev/sdb",O_RDONLY); }
    CHECK(block>=0 && !ioctl(block,BLKROGET,&ro) && ro==!rw);
    CHECK(!close(block));
    CHECK(!mount("/dev/sdb","/second","vfat",(rw?0:MS_RDONLY)|MS_NODEV|MS_NOEXEC|MS_NOSUID,"iocharset=iso8859-1"));
    static unsigned pass;
    if (pass==0)
    {
        int f=open("/second/OTHER.TXT",O_CREAT|O_EXCL|O_WRONLY,0600);
        CHECK(f>=0 && write(f,"slot B",6)==6 && !fsync(f) && !close(f));
        CHECK(!rename("/second/OTHER.TXT","/second/ONLYB.TXT"));
    }
    if (pass<3)
    {
        char data[6];
        int f=open("/second/ONLYB.TXT",O_RDONLY);
        CHECK(f>=0 && read(f,data,6)==6 && !memcmp(data,"slot B",6) && !close(f));
    }
    CHECK(access("/mnt/ONLYB.TXT",F_OK) && errno==ENOENT);
    CHECK(access("/second/VIDEO",F_OK) && errno==ENOENT);
    if (pass==1) CHECK(unlink("/second/ONLYB.TXT")<0 && errno==EROFS);
    if (pass==2) CHECK(!unlink("/second/ONLYB.TXT"));
    if (pass==3) CHECK(access("/second/ONLYB.TXT",F_OK) && errno==ENOENT);
    printf("Dual LUN pass %u, independent sda and sdb, writable=%d\n",++pass,rw);
#endif
    return p;
}

static void detach(pid_t p)
{
#ifdef USB_TEST_DUAL
    CHECK(!umount("/second"));
#endif
    CHECK(!umount("/mnt"));
    usleep(300000); /* let the kernel release its final SCSI commands */
    if (gadget) {
        CHECK(!kill(p, SIGINT));
    } else {
        int fd = open("/sys/devices/platform/vhci_hcd.0/detach", O_WRONLY);
        CHECK(fd >= 0 && write(fd, port, strlen(port)) == (ssize_t)strlen(port));
        close(fd);
    }
    int status;
    CHECK(waitpid(p, &status, 0) == p);
    if (status) printf("disk service wait status %#x\n", status);
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status));
    for (int i = 0; i < 50 && !access("/dev/sda", F_OK); i++) usleep(100000);
    CHECK(access("/dev/sda", F_OK));
}

static void verify_lock(void)
{
    pid_t p = fork();
    CHECK(p >= 0);
    if (!p)
    {
        if (with_fuse) CHECK(!setgid(1000) && !setuid(1000));
        int fd = open(image, O_RDONLY);
        CHECK(fd >= 0);
        CHECK(flock(fd, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK);
        _exit(0);
    }
    int status;
    CHECK(waitpid(p, &status, 0) == p && WIFEXITED(status) && !WEXITSTATUS(status));
    puts("Duplicate image lock rejected");
}

static unsigned char src[1252011], dst[sizeof(src)];
static void verify(void)
{
    int fd = open("/mnt/VIDEO/TAKE2.RAW", O_RDONLY);
    CHECK(fd >= 0 && read(fd, dst, sizeof(dst)) == sizeof(dst));
    CHECK(!memcmp(src, dst, sizeof(src)));
    close(fd);
}

int main(void)
{
    if (getpid() != 1 || access("/guest-only-5d4", F_OK)) return 2;
    setbuf(stdout, NULL);
    CHECK(!mount("devtmpfs", "/dev", "devtmpfs", 0, ""));
    CHECK(!mount("sysfs", "/sys", "sysfs", 0, ""));
    for (int i = 0; i < 64; i++)
    {
        char name[32];
        snprintf(name, sizeof(name), "/%d.ko", i);
        if (access(name, F_OK)) break;
        load(name);
    }
#ifdef USB_TEST_SS
    FILE *status = fopen("/sys/devices/platform/vhci_hcd.0/status","r");
    CHECK(status);
    char row[256];
    while (fgets(row,sizeof(row),status))
        if (sscanf(row,"ss %7[0-9]",port)==1) break;
    CHECK(atoi(port)>0);
    fclose(status);
#endif
    gadget = !access("/gadget", F_OK);
    if (gadget) {
        CHECK(!mount("proc", "/proc", "proc", 0, ""));
        CHECK(!mount("configfs", "/sys/kernel/config", "configfs", 0, ""));
        puts("Peripheral port test via dummy_hcd");
    }
    direct = !access("/guest_disk.py", F_OK);
    if (direct) {
        CHECK(!mount("proc", "/proc", "proc", 0, ""));
        CHECK(!mkdir("/A:", 0755));
        CHECK(!rename("/media.img", "/A:/MLDISK.IMG"));
    }
    with_fuse = !access("/guest_fuse.py", F_OK);
    pid_t daemon = with_fuse ? start_fuse() : -1;
#ifdef USB_TEST_EX
    {
    pid_t ex=drive(1);
    CHECK(!mkdir("/mnt/mnt/sd/DCIM",0755));
    int keep=open("/mnt/mnt/sd/DCIM/retained.bin",O_CREAT|O_EXCL|O_WRONLY,0600);
    CHECK(keep>=0 && write(keep,"unchanged",9)==9 && !close(keep));
    /* Force root chain growth on a 32 KiB cluster image. */
    for(int j=0;j<360;j++)
    {
        char name[128];
        snprintf(name,sizeof(name),"/mnt/mnt/sd/entry%04d.txt",j);
        int file=open(name,O_CREAT|O_EXCL|O_WRONLY,0600);
        CHECK(file>=0 && !close(file));
    }
    detach(ex);
    verify_exfat();
    ex=drive(1);
    CHECK(!access("/mnt/mnt/sd/entry0359.txt",F_OK));
    CHECK(!access("/mnt/proc/meminfo",R_OK) && !access("/mnt/mnt/sd",W_OK));
    int pref_ex=open("/mnt/sys/next",O_RDWR);
    CHECK(pref_ex>=0 && write(pref_ex,"4\n",2)==2 && !fsync(pref_ex) && !close(pref_ex));
    int mem_ex=open("/mnt/dev/mem",O_RDWR);
    CHECK(mem_ex>=0 && pwrite(mem_ex,"RAM!",4,65532)==4 && !fsync(mem_ex) && !close(mem_ex));
    CHECK(!mkdir("/mnt/mnt/sd/test folder",0755));
    int f=open("/mnt/mnt/sd/test folder/data.bin",O_CREAT|O_EXCL|O_RDWR,0600);
    CHECK(f>=0);
    for(unsigned i=0;i<sizeof(src);i++)src[i]=i*11u^(i>>8);
    CHECK(write(f,src,sizeof(src))==sizeof(src));
    memset(src+65530,42,70001);
    CHECK(pwrite(f,src+65530,70001,65530)==70001 && !fsync(f) && !close(f));
    CHECK(!rename("/mnt/mnt/sd/test folder/data.bin","/mnt/mnt/sd/test folder/final.bin"));
    detach(ex);
    verify_exfat();
    ex=drive(0);
    CHECK(access("/mnt/mnt",F_OK) && errno==ENOENT);
    f=open("/mnt/test folder/final.bin",O_RDONLY);
    CHECK(f>=0 && read(f,dst,sizeof(dst))==sizeof(dst) && !memcmp(src,dst,sizeof(src)) && !close(f));
    detach(ex);
    puts("Native exFAT verified 1252011 bytes, partial overwrite, rename and no virtual dirs");
    ex=drive(1);
    CHECK(!unlink("/mnt/mnt/sd/test folder/final.bin") && !rmdir("/mnt/mnt/sd/test folder"));
    detach(ex);
    verify_exfat();
    ex=drive(0);
    CHECK(access("/mnt/test folder",F_OK) && errno==ENOENT);
    keep=open("/mnt/DCIM/retained.bin",O_RDONLY);
    CHECK(keep>=0 && read(keep,dst,9)==9 && !memcmp(dst,"unchanged",9) && !close(keep));
    CHECK(!access("/mnt/entry0359.txt",F_OK));
    puts("Pre-existing nested contents and 360 root entries survived");
    detach(ex);
    puts("USB DISK TEST PASSED: nested writable exFAT and deletion persisted");
    reboot(RB_POWER_OFF);
    return 0;
    }
#endif
#ifdef USB_TEST_CFS
    pid_t cfs=drive(1);
    const char *paths[]={"/mnt/sys/sensor","/mnt/proc/meminfo","/mnt/proc/cpuinfo","/mnt/sys/status","/mnt/mnt/sd/HELLO.txt"};
    const char *match[]={"iso_code=80","12345","Cortex-R","battery_bars=5","WORLD!"};
    for(unsigned i=0;i<5;i++)
    {
        char data[512]={0};int f=open(paths[i],O_RDONLY);
        CHECK(f>=0 && read(f,data,511)>0 && strstr(data,match[i]) && !close(f));
    }
    CHECK(access("/mnt/mnt/cf",F_OK) && errno==ENOENT);
    int movie=open("/mnt/mnt/sd/DCIM/A long filename.MOV",O_RDONLY);
    CHECK(movie>=0 && pread(movie,dst,sizeof(dst),32767)==sizeof(dst));
    for(unsigned i=0;i<sizeof(dst);i++)CHECK(dst[i]==(unsigned char)((32767+i)^((32767+i)>>13)));
    CHECK(!close(movie));
    int big=open("/mnt/mnt/sd/DCIM/BIG.MLV",O_RDONLY);
    CHECK(big>=0 && pread(big,dst,512,4294966784LL)==511 && !close(big));
    int raw=open("/mnt/dev/sensor",O_RDONLY);
    struct stat st;
    CHECK(raw>=0 && !fstat(raw,&st) && st.st_size==2823552 && read(raw,dst,512)==512 && !close(raw));
    for(int i=0;i<100 && access("/dev/sdb",F_OK);i++)usleep(50000);
    int sensor_fd=open("/dev/sdb",O_RDONLY|O_DIRECT),readonly=0;
    CHECK(sensor_fd>=0 && !ioctl(sensor_fd,BLKROGET,&readonly) && readonly==1);
    static unsigned char frames[8192] __attribute__((aligned(4096)));
    CHECK(pread(sensor_fd,frames,4096,0)==4096 && pread(sensor_fd,frames+4096,4096,0)==4096);
    CHECK(frames[0]!=frames[4096] && !close(sensor_fd));
    puts("Live sensor LUN direct reads changed. Nested card files and 4GiB-1 tail passed.");
    int scratch=open("/mnt/dev/mem",O_RDWR);
    CHECK(scratch>=0 && pwrite(scratch,"test",4,65532)==4 && !fsync(scratch) && !close(scratch));
    int pref=open("/mnt/sys/next",O_RDWR);
    CHECK(pref>=0 && write(pref,"4\n",2)==2 && !fsync(pref) && !close(pref));
    CHECK(!umount("/mnt") && !mount("/dev/sda","/mnt","vfat",MS_NODEV|MS_NOEXEC|MS_NOSUID,"iocharset=iso8859-1"));
    scratch=open("/mnt/dev/mem",O_RDONLY);
    char result[4];
    CHECK(scratch>=0 && pread(scratch,result,4,65532)==4 && !memcmp(result,"test",4) && !close(scratch));
    detach(cfs);
    puts("USB DISK TEST PASSED: Camera FS native status, SD file reads, scratch, preference and remount");
    reboot(RB_POWER_OFF);
    return 0;
#endif
#ifdef USB_TEST_RAM_WRITE
    for (int attempt=0;attempt<2;attempt++)
    {
        pid_t child=drive(1);
        CHECK(!access("/mnt/HELLO.TXT",R_OK));
        CHECK(access("/mnt/TEST.BIN",F_OK) && errno==ENOENT);
        int out=open("/mnt/NEW.BIN",O_CREAT|O_WRONLY|O_EXCL,0600);
        CHECK(out>=0);
        for(unsigned i=0;i<sizeof(src);i++) src[i]=i*11u^(i>>7);
        CHECK(write(out,src,sizeof(src))==sizeof(src));
        memset(src+65534,0x71,8193);
        CHECK(pwrite(out,src+65534,8193,65534)==8193 && !fsync(out) && !close(out));
        CHECK(!rename("/mnt/NEW.BIN","/mnt/TEST.BIN"));
        CHECK(!umount("/mnt"));
        CHECK(!mount("/dev/sda","/mnt","vfat",MS_NODEV|MS_NOEXEC|MS_NOSUID,"iocharset=iso8859-1"));
        int in=open("/mnt/TEST.BIN",O_RDONLY);
        CHECK(in>=0 && read(in,dst,sizeof(dst))==sizeof(dst) && !memcmp(src,dst,sizeof(src)) && !close(in));
        CHECK(!unlink("/mnt/HELLO.TXT"));
        detach(child);
    }
    puts("USB DISK TEST PASSED: RAM write, edit, remount, readback and discard twice");
    reboot(RB_POWER_OFF);
    return 0;
#endif
#ifdef USB_TEST_RAMDISK
    for (int i=0;i<2;i++)
    {
        pid_t child=drive(0);
        char data[128];
        const char expected[]="5D4 RAM disk. Neither camera card is exported.\r\n";
        int hello=open("/mnt/HELLO.TXT",O_RDONLY);
        CHECK(hello>=0 && read(hello,data,sizeof(data))==sizeof(expected)-1);
        CHECK(!memcmp(data,expected,sizeof(expected)-1) && !close(hello));
        CHECK(unlink("/mnt/HELLO.TXT")<0 && errno==EROFS);
        detach(child);
    }
    puts("USB DISK TEST PASSED: RAM disk HELLO.TXT, protected, twice");
    reboot(RB_POWER_OFF);
    return 0;
#endif
    pid_t p = drive(1);
    if (!direct) verify_lock();
    CHECK(!mkdir("/mnt/VIDEO", 0700));
    int f = open("/mnt/VIDEO/TAKE1.RAW", O_CREAT | O_WRONLY | O_EXCL, 0600);
    CHECK(f >= 0);
    for (unsigned i = 0; i < sizeof(src); i++) src[i] = i * 7u ^ (i >> 13);
    CHECK(write(f, src, sizeof(src)) == sizeof(src));
    memset(src + 65534, 0xcc, 8193);
    CHECK(pwrite(f, src + 65534, 8193, 65534) == 8193);
    CHECK(!fsync(f) && !close(f));
    CHECK(!rename("/mnt/VIDEO/TAKE1.RAW", "/mnt/VIDEO/TAKE2.RAW"));
    verify();
    detach(p);
    p = drive(0);
    verify();
    CHECK(unlink("/mnt/VIDEO/TAKE2.RAW") < 0 && errno == EROFS);
    detach(p);
    p = drive(1);
    verify();
    CHECK(!unlink("/mnt/VIDEO/TAKE2.RAW"));
    CHECK(!rmdir("/mnt/VIDEO"));
    detach(p);
    p = drive(0);
    CHECK(access("/mnt/VIDEO", F_OK) && errno == ENOENT);
    detach(p);
    if (with_fuse)
    {
        CHECK(!umount("/camera"));
        int status;
        CHECK(waitpid(daemon, &status, 0) == daemon && WIFEXITED(status) && !WEXITSTATUS(status));
    }
    puts("USB DISK TEST PASSED: four attachments, VFAT CRUD, write protection, persistence");
    reboot(RB_POWER_OFF);
    return 0;
}
