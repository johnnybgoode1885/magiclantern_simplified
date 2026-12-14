/* PID 1 of the throwaway guest. No USB passthrough or shared filesystems. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { perror(#x); goto fail; } } while (0)
int main(void)
{
    if (getpid() != 1 || access("/ptp-test-guest", F_OK)) return 2;
    setbuf(stdout, NULL);
    CHECK(!mount("devtmpfs", "/dev", "devtmpfs", 0, ""));
    CHECK(!mount("sysfs", "/sys", "sysfs", 0, ""));
    CHECK(!mount("proc", "/proc", "proc", 0, ""));
    for (int i = 0; i < 64; i++) {
        char name[32];
        snprintf(name, sizeof(name), "/%d.ko", i);
        if (access(name, F_OK)) break;
        int fd = open(name, O_RDONLY);
        CHECK(fd >= 0 && !syscall(SYS_finit_module, fd, "", 0));
        close(fd);
    }
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        setenv("PATH", "/usr/bin:/bin", 1);
        setenv("PYTHONHOME", "/usr", 1);
        execl("/usr/bin/python3", "python3", "-u", "-B", "-S", "/ptp_guest.py", NULL);
        _exit(127);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child);
    if (!WIFEXITED(status) || WEXITSTATUS(status)) goto fail;
    puts("USB PTP GUEST PASSED");
    reboot(RB_POWER_OFF);
    return 0;
fail:
    puts("USB PTP GUEST FAILED");
    reboot(RB_POWER_OFF);
    return 1;
}
