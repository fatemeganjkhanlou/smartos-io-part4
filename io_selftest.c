#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include "smartos_io.h"

#define DEV "/dev/smartos_io"

static int fails;
static int fd;

static void check(int ok, const char *name)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        fails++;
}

static struct smartos_stats stats(void)
{
    struct smartos_stats st;

    memset(&st, 0, sizeof(st));
    ioctl(fd, SMARTOS_IOC_GET_STATS, &st);
    return st;
}

static void set_timer(int ms)
{
    ioctl(fd, SMARTOS_IOC_TIMER, &ms);
}

static void test_basic(void)
{
    char buf[32] = {0};
    ssize_t n;

    ioctl(fd, SMARTOS_IOC_CLEAR);
    check(stats().used == 0, "clear empties the buffer");

    n = write(fd, "hello", 5);
    check(n == 5, "write returns 5");
    n = read(fd, buf, sizeof(buf) - 1);
    check(n == 5 && strcmp(buf, "hello") == 0, "read returns the same data");
}

static void test_empty_full(void)
{
    char big[2048];
    char tmp[10];
    ssize_t n;

    ioctl(fd, SMARTOS_IOC_CLEAR);
    n = read(fd, tmp, sizeof(tmp));
    check(n == -1 && errno == EAGAIN, "read on empty buffer gives EAGAIN");

    memset(big, 'A', sizeof(big));
    n = write(fd, big, sizeof(big));
    check(n == 1024, "write of 2048 bytes stores only 1024");
    n = write(fd, "x", 1);
    check(n == -1 && errno == EAGAIN, "write on full buffer gives EAGAIN");
    check(stats().used == 1024, "stats report a full buffer");
    ioctl(fd, SMARTOS_IOC_CLEAR);
}

static void test_wrap(void)
{
    char a[1000], b[500], out[1024];
    ssize_t n;
    int ok = 1, i;

    memset(a, 'A', sizeof(a));
    memset(b, 'B', sizeof(b));
    ioctl(fd, SMARTOS_IOC_CLEAR);

    write(fd, a, sizeof(a));
    read(fd, out, 600);
    write(fd, b, sizeof(b));
    check(stats().used == 900, "wrap-around: 900 bytes stored");

    n = read(fd, out, sizeof(out));
    check(n == 900, "wrap-around: 900 bytes read back");
    for (i = 0; i < 400; i++)
        if (out[i] != 'A')
            ok = 0;
    for (i = 400; i < 900; i++)
        if (out[i] != 'B')
            ok = 0;
    check(ok, "wrap-around: data order is preserved");
}

static void test_ioctl_errors(void)
{
    int ms = 5;
    int r;

    r = ioctl(fd, SMARTOS_IOC_TIMER, &ms);
    check(r == -1 && errno == EINVAL, "timer below 10 ms is rejected");
    r = ioctl(fd, _IO('Z', 99));
    check(r == -1 && errno == ENOTTY, "unknown command is rejected");
}

static void test_blocking(void)
{
    char buf[16] = {0};
    int bfd, w;
    pid_t pid;
    ssize_t n;

    ioctl(fd, SMARTOS_IOC_CLEAR);
    pid = fork();
    if (pid == 0) {
        sleep(1);
        w = open(DEV, O_WRONLY);
        write(w, "wake", 4);
        close(w);
        _exit(0);
    }
    bfd = open(DEV, O_RDONLY);
    n = read(bfd, buf, sizeof(buf));
    close(bfd);
    waitpid(pid, NULL, 0);
    check(n == 4 && memcmp(buf, "wake", 4) == 0,
          "blocking read wakes up when data arrives");
}

static void test_timer(void)
{
    struct pollfd p = { .fd = fd, .events = POLLIN };
    char buf[64] = {0};
    int r;
    ssize_t n;

    ioctl(fd, SMARTOS_IOC_CLEAR);
    set_timer(100);
    r = poll(&p, 1, 2000);
    check(r == 1 && (p.revents & POLLIN), "poll reports data after a tick");
    n = read(fd, buf, sizeof(buf) - 1);
    check(n > 0 && strncmp(buf, "tick", 4) == 0, "tick message arrives");
    check(stats().tick_ms == 100, "stats show the tick period");
    set_timer(0);
    check(stats().tick_ms == 0, "timer can be stopped");
}

static void test_drop(void)
{
    unsigned long long before;
    struct smartos_stats st;

    ioctl(fd, SMARTOS_IOC_CLEAR);
    before = stats().dropped;
    set_timer(10);
    sleep(3);
    set_timer(0);
    st = stats();
    check(st.used > 0 && st.dropped > before,
          "ticks are dropped when the buffer is full");
}

static void test_proc(void)
{
    char buf[1024] = {0};
    ssize_t n = -1;
    int pf = open("/proc/smartos_io", O_RDONLY);

    if (pf >= 0) {
        n = read(pf, buf, sizeof(buf) - 1);
        close(pf);
    }
    check(n > 0 && strstr(buf, "buffer size") != NULL,
          "/proc/smartos_io shows the status");
}

int main(void)
{
    fd = open(DEV, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/smartos_io (module loaded? use sudo)");
        return 1;
    }

    printf("Smart OS I/O driver self-test\n\n");
    test_basic();
    test_empty_full();
    test_wrap();
    test_ioctl_errors();
    test_blocking();
    test_timer();
    test_drop();
    test_proc();

    ioctl(fd, SMARTOS_IOC_CLEAR);
    set_timer(0);
    close(fd);

    printf("\n%s\n", fails ? "SOME TESTS FAILED" : "ALL TESTS PASSED");
    return fails ? 1 : 0;
}
