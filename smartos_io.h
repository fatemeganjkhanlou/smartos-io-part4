#ifndef SMARTOS_IO_H
#define SMARTOS_IO_H

#include <linux/ioctl.h>
#include <linux/types.h>

struct smartos_stats {
    __u64 total_in;    /* bytes written into the buffer */
    __u64 total_out;   /* bytes read from the buffer */
    __u64 used;        /* bytes currently stored */
    __u64 size;        /* buffer capacity */
    __u64 tick_count;  /* simulated interrupts so far */
    __u64 dropped;     /* ticks dropped because buffer was full */
    __u64 tick_ms;     /* current tick period, 0 = stopped */
};

#define SMARTOS_IOC_MAGIC     'S'
#define SMARTOS_IOC_CLEAR     _IO(SMARTOS_IOC_MAGIC, 0)
#define SMARTOS_IOC_GET_STATS _IOR(SMARTOS_IOC_MAGIC, 1, struct smartos_stats)
#define SMARTOS_IOC_TIMER     _IOW(SMARTOS_IOC_MAGIC, 2, int)

#endif
