/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Local virtual high-speed USB flash drive. No network listener. The only
 * backing medium accepted is a preformatted, exclusively owned FAT image.
 * Uses Linux vhci_hcd. See doc/5d4-research/usb-storage.md. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../modules/usbstor/msc/luns.h"

#ifdef USB_TEST_SS
#include "../modules/usbstor/msc/native.h"
#include "template.h"
#ifdef USB_TEST_EX
#include "../modules/usbplus/tests/cfs_mock.h"
#include "../modules/usbplus/cfs_exfat.h"
#elif defined(USB_TEST_CFS)
#include "../modules/usbplus/tests/cfs_mock.h"
#elif defined(USB_TEST_RAM_WRITE)
#include "../modules/usbplus/disk_ram_rw.h"
static uint8_t test_volume[2880*512];
#elif defined(USB_TEST_RAMDISK)
#include "../modules/usbplus/ramdisk.h"
#endif
#define VHCI_SPEED "5"
#else
#define VHCI_SPEED "3"
#endif
#define VHCI "/sys/devices/platform/vhci_hcd.0/attach"
#define MAX_TRANSFER (1024u * 1024)
static uint8_t buf[MAX_TRANSFER];
/* Latch a short read, failed flush or disconnected mount. Never resume
 * writes to a replacement card through a stale session. */
static int media_error;

static int io_exact(int fd, void *p, unsigned len, int writing)
{
    while (len)
    {
        ssize_t n = writing ? write(fd, p, len) : read(fd, p, len);
        if (n == -1 && errno == EINTR) continue;
        if (n <= 0) return 0;
        p = (uint8_t *)p + n;
        len -= n;
    }
    return 1;
}

static int read_blocks(void *fd, uint32_t sector, uint8_t *data, uint32_t count)
{
    size_t n = count * BOT_SECTOR;
    if (media_error || pread(*(int *)fd, data, n, (off_t)sector * BOT_SECTOR) != (ssize_t)n)
        media_error = 1;
    return !media_error;
}
static int write_blocks(void *fd, uint32_t sector, const uint8_t *data, uint32_t count)
{
    size_t n = count * BOT_SECTOR;
    if (media_error || pwrite(*(int *)fd, data, n, (off_t)sector * BOT_SECTOR) != (ssize_t)n)
        media_error = 1;
    return !media_error;
}
static int sync_image(void *fd)
{
    if (!media_error && fsync(*(int *)fd)) media_error = 1;
    return !media_error;
}

/* No partition devices, symlinks, arbitrary sized files or sparse extension.
 * This is a BPB check. A clean fsck and single-owner access are still required. */
static int open_image(const char *path, int rw, struct bot *dev, int *fd)
{
    struct stat st, before;
    uint8_t sector[BOT_SECTOR];
    if (lstat(path, &before) || !S_ISREG(before.st_mode)) return 0;
    *fd = open(path, (rw ? O_RDWR : O_RDONLY) | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (*fd < 0 || fstat(*fd, &st) || !S_ISREG(st.st_mode) ||
        st.st_dev != before.st_dev || st.st_ino != before.st_ino ||
        st.st_size < 1024 * 1024 || st.st_size > UINT32_MAX ||
        st.st_size % BOT_SECTOR || flock(*fd, LOCK_EX | LOCK_NB) ||
        !read_blocks(fd, 0, sector, 1)) return 0;
#ifdef USB_TEST_EX
    if(access("/guest-only-5d4",F_OK) || memcmp(sector+3,"EXFAT   ",8))return 0;
    struct bot_medium volume={fd,st.st_size/512,read_blocks,rw?write_blocks:NULL,rw?sync_image:NULL};
    if(!bot_init(dev,&volume))return 0;
    if(!rw)return 1;
    (void)cfs_open;(void)cfs_next;(void)pixels;
    return ex_open(dev,(struct cfs *)(void*)test_volume,0);
#endif
    uint32_t n = sector[19] | sector[20] << 8;
    if (!n)
        n = sector[32] | sector[33] << 8 | sector[34] << 16 | (uint32_t)sector[35] << 24;
    if (n != st.st_size / BOT_SECTOR || sector[510] != 0x55 || sector[511] != 0xaa ||
        sector[11] || sector[12] != 2 || !sector[13] || (sector[13] & (sector[13]-1)) ||
        (sector[16] != 1 && sector[16] != 2)) return 0;
    struct bot_medium image = {fd, n, read_blocks, rw ? write_blocks : NULL,
                               rw ? sync_image : NULL};
    return bot_init(dev, &image);
}

static int control(struct bot_bus *dev, const uint8_t *setup, uint8_t *dst, unsigned n)
{
    /* Private lab identity. Never used for the physical camera. */
#ifdef USB_TEST_SS
    static const uint8_t device[] = {18,1,0,3,0,0,0,9,9,18,1,0,0,1,0,0,0,1};
    static const uint8_t bos[] = {5,15,22,0,2,7,16,2,2,0,0,0,10,16,3,0,14,0,1,10,0,1};
    uint8_t config[44];
    if (msc_config(ptp_template,sizeof(ptp_template),config,sizeof(config)) != sizeof(config))
        return -1;
#else
    static const uint8_t device[] = {
        18,1,0,2,0,0,0,64, 0x09,0x12, 1,0, 0,1,0,0,0,1
    };
    static const uint8_t config[] = {
        9,2,32,0,1,1,0,0x80,50, 9,4,0,0,2,8,6,0x50,0,
        7,5,0x81,2,0,2,0, 7,5,0x02,2,0,2,0
    };
#endif
    uint16_t key = setup[0] << 8 | setup[1];
    unsigned requested = setup[6] | setup[7] << 8;
    if (requested < n) n = requested;
    if (!n && requested) return -1;
#ifdef USB_TEST_SS
    if (key == 0x8006 && setup[3]==15)
    {
        if (n > sizeof(bos)) n = sizeof(bos);
        memcpy(dst,bos,n);
        return (int)n;
    }
#endif
    if (key == 0x8006 && (setup[3] == 1 || setup[3] == 2))
    {
        unsigned len = setup[3] == 1 ? sizeof(device) : sizeof(config);
        if (len > n) len = n;
        memcpy(dst, setup[3] == 1 ? device : config, len);
        return (int)len;
    }
    if (key == 0x8000 || key == 0x8100 || key == 0x8200)
    {
        dst[0] = dst[1] = 0;
        return n < 2 ? (int)n : 2;
    }
    if ((key == 0x8008 || key == 0x810a) && n)
    {
        dst[0] = key == 0x8008;
        return 1;
    }
    if (key == 0x0009 || key == 0x010b)
    {
        bus_reset(dev);
        return 0;
    }
    if (key == 0x0201 || key == 0x0005) return 0;
    return bus_class(dev, setup, dst);
}

static int serve(int sock, struct bot_bus *dev)
{
    /* Already attached locally. Start directly at USBIP_CMD_SUBMIT. */
    uint32_t h[12];
    while (io_exact(sock, h, sizeof(h), 0))
    {
        uint32_t command = ntohl(h[0]);
        uint32_t seq = h[1];
        int result = -1;
        unsigned in = ntohl(h[3]), ep = ntohl(h[4]), len = ntohl(h[6]);
        if (command == 1)
        {
            if (len > MAX_TRANSFER || in > 1 || (h[8] && ntohl(h[8]) != UINT32_MAX))
                return 0;
            if (!in && len && !io_exact(sock, buf, len, 0)) return 0;
            if (!ep)
                result = control(dev, (uint8_t *)&h[10], buf, len);
            else if (ep == 1 && in)
                result = bus_in(dev, buf, len);
            else if (ep == 2 && !in)
                result = bus_out(dev, buf, len);
        }
        else if (command != 2) return 0;
        memset(h, 0, sizeof(h));
        h[0] = htonl(command + 2);
        h[1] = seq;
        /* Synchronous backend has no pending URB when UNLINK arrives. */
        if (command == 1 && result < 0) h[5] = htonl(-EPIPE);
        if (result > 0) h[6] = htonl(result);
        if (!io_exact(sock, h, sizeof(h), 1)) return 0;
        if (result > 0 && in && !io_exact(sock, buf, result, 1)) return 0;
    }
    return 1;
}

/* A normal user FUSE mount rejects other UIDs, including uid 0.
 * Open only the vhci control file first. Under sudo, permanently drop
 * privileges to the mounting user before any access to the image. */
static int caller_credentials(void)
{
    if (geteuid() != 0) return 1;
    const char *uid = getenv("SUDO_UID"), *gid = getenv("SUDO_GID");
    if (!uid && !gid) return 1;
    if (!uid || !gid || !*uid || !*gid) return 0;
    char *end;
    unsigned long u = strtoul(uid, &end, 10);
    if (*end || u >= UINT32_MAX) return 0;
    unsigned long g = strtoul(gid, &end, 10);
    if (*end || g >= UINT32_MAX) return 0;
    return !setgroups(0, NULL) && !setresgid(g,g,g) && !setresuid(u,u,u);
}

int main(int argc, char **argv)
{
    struct bot_bus dev = {.count=1};
    int sockets[2], fd, second=-1;
    int rw=argc>=4 && !strcmp(argv[argc-1],"--writable");
    int paths=argc-2-rw;
    if (paths<1 || paths>2 || (paths==2 && argv[3][0]=='-'))
    {
        fprintf(stderr, "usage: %s HS_PORT FAT_IMAGE [SECOND_FAT_IMAGE] [--writable]\n", argv[0]);
        return 2;
    }
    char *end;
    unsigned long port = strtoul(argv[1], &end, 10);
    if (!argv[1][0] || *end || port > 127) return 2;
    int sys = open(VHCI, O_WRONLY | O_CLOEXEC);
    if (sys < 0)
    {
        perror("open " VHCI);
        return 1;
    }
    if (!caller_credentials())
    {
        fprintf(stderr, "Unable to drop to the FUSE mount owner.\n");
        return 1;
    }
    dev.count=paths;
    if (!open_image(argv[2],rw,&dev.unit[0],&fd) ||
        (paths==2 && !open_image(argv[3],rw,&dev.unit[1],&second)))
    {
        fprintf(stderr, "Need an unlocked, preformatted 512-byte FAT image (1 MiB to <4 GiB).\n");
        return 1;
    }
#ifdef USB_TEST_CFS
    const struct bot_medium sensor={test_volume,CFS_SECTORS,sensor_read,NULL,NULL};
    dev.count=2;
    if(!bot_init(&dev.unit[1],&sensor))return 1;
    if (argc!=4 || !rw || access("/guest-only-5d4",F_OK) ||
        !cfs_open(&dev.unit[0],test_volume,pixels) || cfs_next(test_volume)!=5) return 1;
#elif defined(USB_TEST_RAM_WRITE)
    if (argc!=4 || !rw || access("/guest-only-5d4",F_OK) ||
        !disk_ram_open(&dev.unit[0],test_volume)) return 1;
#elif defined(USB_TEST_RAMDISK)
    if (argc != 3 || access("/guest-only-5d4", F_OK) || !ramdisk_open(&dev.unit[0])) return 1;
#endif
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets))
    {
        perror("socketpair");
        return 1;
    }
    char req[80];
    int n = snprintf(req, sizeof(req), "%lu %d %lu " VHCI_SPEED, port, sockets[0], 65537 + port);
    if (write(sys, req, n) != n)
    {
        perror("vhci attach");
        return 1;
    }
    close(sys);
    close(sockets[0]);
    signal(SIGPIPE, SIG_IGN);
    fprintf(stderr, "Virtual drive connected on VHCI port %lu (%s). Unmount and detach before exit.\n",
            port, rw ? "writable" : "read-only");
    int ok = serve(sockets[1], &dev);
    if (!ok && !media_error && (errno == EPIPE || errno == ECONNRESET) &&
        dev.unit[dev.selected].phase != BOT_OUT && !dev.unit[dev.selected].write)
    {
        fprintf(stderr, "VHCI detached during a non-write request.\n");
        ok = 1;
    }
    if (!ok) fprintf(stderr, "VHCI ended during transfer (%s), phase %d\n", strerror(errno), dev.unit[dev.selected].phase);
    close(sockets[1]);
    if (second>=0)
    {
        if (rw && fsync(second)) { perror("sync second image"); ok=0; }
        if (close(second)) { perror("close second image"); ok=0; }
    }
    if (rw && fsync(fd)) { perror("sync image"); ok = 0; }
    if (close(fd)) { perror("close image"); ok = 0; }
    if (media_error) fprintf(stderr, "Image I/O failed. Check the medium before reuse.\n");
#ifdef USB_TEST_CFS
    if (!disk_written || disk_written!=disk_verified || cfs_next(test_volume)!=4) return 1;
    ((struct cfs *)(void*)test_volume)->vol[10][0]=0;
    if(cfs_next(test_volume)!=-1)return 1;
#elif defined(USB_TEST_RAM_WRITE)
    if (!disk_written || disk_written!=disk_verified) return 1;
    printf("RAM sector readback: %u/%u\n",disk_verified,disk_written);
#endif
    return !ok || media_error;
}
