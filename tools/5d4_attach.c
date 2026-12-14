/* Minimal Linux virtual USB attachment helper. Only stdin and a local HS
 * port number cross the privilege boundary. No shell, network or file args. */
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    struct sockaddr_un peer;
    socklen_t size = sizeof(peer);
    if (argc != 2 || getpeername(0, (struct sockaddr *)&peer, &size) ||
        peer.sun_family != AF_UNIX || size != sizeof(sa_family_t)) return 2;
    char *end;
    unsigned long port = strtoul(argv[1], &end, 10);
    if (!*argv[1] || *end || port > 127) return 2;
    int fd = open("/sys/devices/platform/vhci_hcd.0/attach", O_WRONLY);
    if (fd < 0) { perror("open vhci attach"); return 1; }
    char line[64];
    int n = snprintf(line, sizeof(line), "%lu 0 %lu 3", port, 65537 + port);
    if (write(fd, line, n) != n) { perror("vhci attach"); return 1; }
    return close(fd) != 0;
}
