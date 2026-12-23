/* The first and only program of a small virtual machine (usb_linux.py): Linux
 * attaches the emulated player by USB/IP and uses it with its own drivers. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static void end(const char *what)
{
    printf("GUEST %s\n", what);
    fflush(stdout);
    sleep(1);
    reboot(RB_POWER_OFF);
    for (;;)
        pause();
}

static void need(int ok, const char *what)
{
    if (!ok) {
        perror(what);
        end("failed");
    }
}

static void address(int s, unsigned long request, const char *ip)
{
    struct ifreq r = { .ifr_name = "eth0" };
    struct sockaddr_in *a = (struct sockaddr_in *)&r.ifr_addr;
    a->sin_family = AF_INET;
    inet_pton(AF_INET, ip, &a->sin_addr);
    need(!ioctl(s, request, &r), "address");
}

static void get(int s, void *to, size_t n)
{
    for (ssize_t got; n; n -= (size_t)got, to = (char *)to + got)
        need((got = read(s, to, n)) > 0, "read");
}

static int wait_file(const char *path, int seconds)
{
    for (int i = 0; i < seconds * 10; i++, usleep(100000))
        if (!access(path, F_OK))
            return 1;
    return 0;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    int port = argc > 1 ? atoi(argv[1]) : 0;
    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir("/proc", 0755), mkdir("/sys", 0755), mkdir("/dev", 0755), mkdir("/mnt", 0755);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sys", "/sys", "sysfs", 0, NULL);
    mount("dev", "/dev", "devtmpfs", 0, NULL);

    char line[256];
    FILE *f = fopen("/modules/order", "r");
    need(f != NULL, "modules");
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        int fd = open(line, O_RDONLY);
        if (syscall(SYS_finit_module, fd, "", strstr(line, ".zst") ? 4 : 0))
            perror(line);
        close(fd);
    }
    f = fopen("/port", "r");
    need(f && fscanf(f, "%d", &port) == 1, "port");

    need(wait_file("/sys/class/net/eth0", 10), "network card");
    int s = socket(AF_INET, SOCK_STREAM, 0);
    address(s, SIOCSIFADDR, "10.0.2.15");
    address(s, SIOCSIFNETMASK, "255.255.255.0");
    struct ifreq up = { .ifr_name = "eth0", .ifr_flags = IFF_UP | IFF_RUNNING };
    need(!ioctl(s, SIOCSIFFLAGS, &up), "network up");

    /* what `usbip attach` does */
    struct sockaddr_in host = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    inet_pton(AF_INET, "10.0.2.2", &host.sin_addr);
    need(!connect(s, (struct sockaddr *)&host, sizeof host), "connect");
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &(int){ 1 }, sizeof(int));
    unsigned char ask[40] = { 1, 0x11, 0x80, 3 }, answer[320];
    strcpy((char *)ask + 8, "1-1");
    need(write(s, ask, sizeof ask) == sizeof ask, "ask");
    get(s, answer, 8);
    need(!answer[7], "the player's USB is not to be had");
    get(s, answer + 8, 312);
    unsigned bus = ntohl(*(uint32_t *)(answer + 8 + 288)),
             dev = ntohl(*(uint32_t *)(answer + 8 + 292)),
             speed = ntohl(*(uint32_t *)(answer + 8 + 296));
    printf("GUEST bus %u device %u speed %u\n", bus, dev, speed);
    int fd = open("/sys/devices/platform/vhci_hcd.0/attach", O_WRONLY);
    need(fd >= 0, "vhci_hcd");
    int n = snprintf(line, sizeof line, "0 %d %u %u", s, bus << 16 | dev, speed);
    need(write(fd, line, (size_t)n) == n, "attach");
    close(s);

    need(wait_file("/dev/sda1", 40) || !access("/dev/sda", F_OK), "disk");
    const char *disk = access("/dev/sda1", F_OK) ? "/dev/sda" : "/dev/sda1";
    int d = open("/dev/sda", O_RDONLY | O_DIRECT);
    void *buffer = NULL;
    need(d >= 0 && !posix_memalign(&buffer, 4096, 1 << 20), "open");
    double start = now();
    for (int i = 0; i < 4; i++)
        need(read(d, buffer, 1 << 20) == 1 << 20, "read disk");
    printf("GUEST read %.0f KB/s\n", 4096 / (now() - start));
    close(d);
    need(!mount(disk, "/mnt", "vfat", 0, NULL), "mount");
    f = fopen("/mnt/linux.txt", "w");
    need(f && fputs("written by Linux\n", f) > 0 && !fclose(f), "write");
    int entries = 0;
    DIR *dir = opendir("/mnt/.rockbox");
    need(dir != NULL, ".rockbox");
    while (readdir(dir))
        entries++;
    closedir(dir);
    printf("GUEST %d files in .rockbox\n", entries);
    sync();
    need(!umount("/mnt"), "unmount");
    end("done");
}
