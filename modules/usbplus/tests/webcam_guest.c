/* This program runs only as PID 1 in the disposable webcam test initramfs. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BYTES = 640 * 360 * 2, FRAMES = 5 };
static unsigned char bars[FRAMES][BYTES];

static void fail(const char *where)
{
    perror(where);
    puts("WEBCAM TEST FAILED");
    reboot(RB_POWER_OFF);
    _exit(1);
}
#define CHECK(e) do { if (!(e)) fail(#e); } while (0)

static void load(const char *path, const char *params)
{
    int fd = open(path, O_RDONLY);
    CHECK(fd >= 0 && !syscall(SYS_finit_module, fd, params, 0));
    close(fd);
}

static void producer(void)
{
    int out = open("/dev/ml5d4uvc", O_WRONLY);
    CHECK(out >= 0 && open("/dev/ml5d4uvc", O_WRONLY) < 0 && errno == EBUSY);
    CHECK(write(out, bars, BYTES + 1) == BYTES + 1);
    usleep(40000);
    for (int i = 1; i < FRAMES; ++i) {
        /* Same fragmented byte stream as a shell pipe, including split pixels. */
        int pos = (i == 1);
        while (pos < BYTES) {
            int n = BYTES - pos < 8191 ? BYTES - pos : 8191;
            int result = write(out, bars[i] + pos, n);
            CHECK(result > 0);
            pos += result;
        }
        usleep(40000);
    }
    close(out);
    _exit(0);
}

static void session(void)
{
    int fd = open("/dev/video0", O_RDWR | O_NONBLOCK);
    CHECK(fd >= 0);
    struct v4l2_capability cap = {0};
    CHECK(!ioctl(fd, VIDIOC_QUERYCAP, &cap));
    CHECK(!strcmp((char *)cap.driver, "uvcvideo"));
    printf("USB webcam: %s, %s\n", cap.driver, cap.card);
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    struct v4l2_format fmt = { .type = type };
    fmt.fmt.pix.width = 640;
    fmt.fmt.pix.height = 360;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    CHECK(!ioctl(fd, VIDIOC_S_FMT, &fmt));
    CHECK(fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_YUYV &&
          fmt.fmt.pix.width == 640 && fmt.fmt.pix.height == 360 &&
          fmt.fmt.pix.sizeimage == BYTES);
    struct v4l2_streamparm parms = { .type = type };
    CHECK(!ioctl(fd, VIDIOC_G_PARM, &parms));
    CHECK(parms.parm.capture.timeperframe.numerator &&
          25 * parms.parm.capture.timeperframe.numerator == parms.parm.capture.timeperframe.denominator);
    struct v4l2_requestbuffers req = { .count = 4, .type = type, .memory = V4L2_MEMORY_MMAP };
    CHECK(!ioctl(fd, VIDIOC_REQBUFS, &req) && req.count == 4);
    void *mapping[4];
    unsigned length[4];
    for (unsigned i = 0; i < req.count; ++i) {
        struct v4l2_buffer buffer = { .type = type, .memory = req.memory, .index = i };
        CHECK(!ioctl(fd, VIDIOC_QUERYBUF, &buffer));
        length[i] = buffer.length;
        mapping[i] = mmap(NULL, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buffer.m.offset);
        CHECK(mapping[i] != MAP_FAILED && buffer.length >= BYTES);
        CHECK(!ioctl(fd, VIDIOC_QBUF, &buffer));
    }
    CHECK(!ioctl(fd, VIDIOC_STREAMON, &type));
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        close(fd);
        producer();
    }
    for (unsigned i = 0; i < FRAMES; ++i) {
        struct pollfd events = { .fd = fd, .events = POLLIN };
        struct v4l2_buffer buffer = { .type = type, .memory = req.memory };
        CHECK(poll(&events, 1, 4000) == 1);
        CHECK(!ioctl(fd, VIDIOC_DQBUF, &buffer));
        CHECK(buffer.index < 4 && !(buffer.flags & V4L2_BUF_FLAG_ERROR));
        CHECK(buffer.bytesused == BYTES && !memcmp(bars[i], mapping[buffer.index], BYTES));
        printf("Frame %u verified, %u bytes\n", i, buffer.bytesused);
        CHECK(!ioctl(fd, VIDIOC_QBUF, &buffer));
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(!ioctl(fd, VIDIOC_STREAMOFF, &type));
    for (unsigned i = 0; i < req.count; ++i) CHECK(!munmap(mapping[i], length[i]));
    close(fd);
}

int main(void)
{
    if (getpid() != 1 || access("/webcam-guest-only", F_OK)) return 2;
    setbuf(stdout, NULL);
    CHECK(!mount("devtmpfs", "/dev", "devtmpfs", 0, ""));
    CHECK(!mount("sysfs", "/sys", "sysfs", 0, ""));
    int fd = open("/bars", O_RDONLY);
    CHECK(fd >= 0 && read(fd, bars, sizeof(bars)) == sizeof(bars));
    close(fd);
    for (int i = 0; i < 64; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "/%d.ko", i);
        if (access(name, F_OK)) break;
        load(name, "");
    }
    load("/ml5d4uvc.ko", "vendor=0xffff product=0x5d40");
    for (int i = 0; i < 80 && access("/dev/video0", F_OK); ++i) usleep(100000);
    session();
    /* The host stopped reading. No pending fragment may leak into the
     * next streaming session. A partial write is discarded on close. */
    fd = open("/dev/ml5d4uvc", O_WRONLY);
    CHECK(fd >= 0 && write(fd, bars, BYTES + 129) == BYTES + 129);
    close(fd);
    session();
    fd = open("/sys/module/ml5d4uvc/parameters/delivered", O_RDONLY);
    char count[32] = {0};
    CHECK(fd >= 0 && read(fd, count, sizeof(count)-1) > 0 && atoi(count) == 10);
    close(fd);
    fd = open("/sys/module/ml5d4uvc/parameters/dropped", O_RDONLY);
    CHECK(fd >= 0 && read(fd, count, sizeof(count)-1) > 0 && atoi(count) == 1);
    close(fd);
    CHECK(!syscall(SYS_delete_module, "ml5d4uvc", O_NONBLOCK));
    puts("USB WEBCAM TEST PASSED: high-speed UVC, 2 starts, 10 frames byte-exact, clean unload");
    reboot(RB_POWER_OFF);
    return 1;
}
