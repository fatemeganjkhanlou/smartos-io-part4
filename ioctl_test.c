#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include "smartos_io.h"

static void usage(const char *p)
{
    printf("usage: %s stats | clear | timer <ms, 0 = stop>\n", p);
}

int main(int argc, char **argv)
{
    int fd, ret = 0;

    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    fd = open("/dev/smartos_io", O_RDWR);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    if (!strcmp(argv[1], "stats")) {
        struct smartos_stats st;

        if (ioctl(fd, SMARTOS_IOC_GET_STATS, &st) < 0) {
            perror("ioctl stats");
            ret = 1;
        } else {
            printf("total_in   : %llu\n", (unsigned long long)st.total_in);
            printf("total_out  : %llu\n", (unsigned long long)st.total_out);
            printf("used/size  : %llu / %llu\n",
                   (unsigned long long)st.used, (unsigned long long)st.size);
            printf("tick_count : %llu\n", (unsigned long long)st.tick_count);
            printf("dropped    : %llu\n", (unsigned long long)st.dropped);
            printf("tick_ms    : %llu\n", (unsigned long long)st.tick_ms);
        }
    } else if (!strcmp(argv[1], "clear")) {
        if (ioctl(fd, SMARTOS_IOC_CLEAR) < 0) {
            perror("ioctl clear");
            ret = 1;
        } else {
            printf("buffer cleared\n");
        }
    } else if (!strcmp(argv[1], "timer") && argc >= 3) {
        int ms = atoi(argv[2]);

        if (ioctl(fd, SMARTOS_IOC_TIMER, &ms) < 0) {
            perror("ioctl timer");
            ret = 1;
        } else {
            printf("timer set to %d ms\n", ms);
        }
    } else {
        usage(argv[0]);
        ret = 1;
    }

    close(fd);
    return ret;
}
